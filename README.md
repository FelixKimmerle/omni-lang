# omni: one parser and compiler for any language

omni reads a **language definition at run time** and uses it to run programs
written in that language. A `.lang` file contains:

1. the **tokens** (regular expressions),
2. the **grammar** (any context-free grammar: ambiguous, left- or right-recursive, with empty rules),
3. the **semantics**: for every grammar rule, a template saying what it means in a small core language,
4. optionally, the **typing**: for every grammar rule, equations between types, so that programs are type-checked before they run.

Optionally the file also contains a program to run. omni needs no parser
generator, and no code is generated or hand-written per language. The same
binary runs Brainfuck, a small imperative language, a Lua subset with
closures and tables, a statically typed C-like language, a Python-like
language with significant indentation, or anything else you describe:

```
$ omni examples/brainfuck/brainfuck.lang examples/brainfuck/hello.bf
Hello World!
$ omni examples/tiny/tiny.lang examples/tiny/fib.tiny
fib(0) = 0
fib(1) = 1
...
$ omni examples/lua/lua.lang examples/lua/demo.lua
fib(20) = 6765
counters: 3 1
loop closures: 10 20 30
...
$ omni examples/cee/cee.lang examples/cee/demo.cee
fib(15) = 610 after 1973 calls
the sum of [2, 3, 5, 7, 11] is 28
...
$ omni examples/python/python.lang examples/python/demo.py
fib(20) = 6765
primes: [2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43, 47]
...
```

The code is meant to be **read**. Every file starts with an explanation of the
idea it implements, and the documents in `docs/` explain the theory. The
expected background is a bachelor's degree in computer science: grammars,
automata, recursion, and some C++.

## Building

The build uses [nobcpp](https://github.com/FelixKimmerle/nobcpp): a single
header, and a build script written in C++. All you need is a C++20 compiler.

```sh
c++ -std=c++20 -o nobcpp nobcpp.cpp     # once; afterwards the script rebuilds itself
./nobcpp                                 # debug build  -> build/debug/
./nobcpp release                         # optimised    -> build/release/
./nobcpp run omni_tests                  # run the tests
./nobcpp run omni -- examples/tiny/tiny.lang examples/tiny/fib.tiny
```

## Using the `omni` tool

```
omni <language.lang> [program] [options]
```

If no program file is given, omni runs the part of the `.lang` file after a
line containing only `%%` (see `examples/brainfuck/hello.lang`). Without a
`semantics` section, omni only parses (see `examples/thesis/`).

These options let you watch every stage of the pipeline:

| option | shows |
| --- | --- |
| `--dump-grammar` | the grammar after expanding `X*`, `X+`, `X?` into helper rules |
| `--dump-tokens` | the tokens of the program |
| `--dump-chart` | all Earley sets: LR(0) states with origin lists (or, with `--earley`, items as in Earley's thesis) |
| `--dump-tree` | the parse tree |
| `--dump-types` | the parse tree with the type of every node (languages with a typing section) |
| `--dump-core` | the program translated into Core |
| `--dump-bytecode` | the compiled bytecode |
| `--stats` | chart size, the time each stage took, and garbage-collector counts |
| `--earley` | uses the plain Earley recognizer instead of the faster LRE one |
| `--no-leo` | turns off Leo's optimisation (compare `--stats` on `examples/thesis/rr.lang`) |

Try `omni examples/thesis/ae.lang --dump-chart --earley` and compare it with page 15 of
Earley's thesis, then drop `--earley` to see the same items grouped into LR(0) states, or `omni examples/tiny/tiny.lang examples/tiny/fib.tiny --dump-core`.

## How it works: the pipeline

```
 .lang file ──load_language──▶ Language: grammar + lexer + semantic actions

 program ──Lexer──▶ tokens ──Earley/LRE──▶ sets ──▶ parse tree ──lowering──▶ Core ──compiler──▶ bytecode ──VM──▶ output
          (regex NFA)          (all parses)    (one parse)  │    (templates)           (stack machine)
                                                            └──type check (if the language has a typing section)
```

The decision the design rests on: **a language's semantics are not given as
bytecode, but as a translation into Core**, a small fixed dynamic language
(variables, `if`, `while`, functions with closures, tables, arrays). So each
language only says *what its constructs mean*. The hard parts are written
once and shared by all languages: scoping, closures, jumps, the virtual
machine and its garbage collector.

## Reading guide

Read the files in this order. Each one starts with an explanation.

| # | file | what you learn |
| - | ---- | -------------- |
| 1 | `src/omni/pipeline.hpp` | the map: all stages and how they connect |
| 2 | `src/omni/lexer/regex.hpp`, `.cpp` | regular expressions → NFA (Thompson's construction), longest match |
| 3 | `src/omni/lexer/dfa.hpp`, `.cpp` | NFA → DFA by the subset construction, built lazily |
| 4 | `src/omni/lexer/lexer.hpp`, `.cpp`, `hooks.*` | tokens, maximal munch, keyword priority, modes, hooks |
| 5 | `src/omni/grammar/grammar.hpp`, `.cpp` | grammars as data, EBNF expansion, nullable symbols |
| 6 | **`docs/earley.md`** | the theory of Earley parsing, with a worked example |
| 7 | `src/omni/earley/chart.hpp`, `.cpp` | the reference recognizer, the nullable fix, Leo's optimisation |
| 8 | `src/omni/earley/forest.hpp` | the interface between recognizers and the tree builder |
| 9 | `src/omni/earley/lr0.hpp`, `.cpp` | the LR(0) automaton, built lazily at run time |
| 10 | `src/omni/earley/lre.hpp`, `.cpp` | McLean & Horspool's faster Earley parser (the default) |
| 11 | `src/omni/earley/parse_tree.hpp`, `.cpp` | from all parses to one: derivations, memoisation, precedence filters |
| 12 | `src/omni/langfile/*` | the `.lang` format: a hand-written lexer and recursive-descent parser |
| 13 | **`docs/backend.md`** | Core, lowering, compilation and the VM |
| 14 | `src/omni/core/core_ast.hpp` | the Core language |
| 15 | `src/omni/semantics/lowering.*` | instantiating templates, hygiene |
| 16 | `src/omni/vm/*` | stack bytecode, closures and cells, call frames, mark-and-sweep GC |
| 17 | **`docs/typing.md`** | attribute grammars, type inference by unification |
| 18 | `src/omni/typing/*` | the typing section, union-find with the occurs check, the checker's walk |
| 19 | `examples/` | six kinds of language definitions: Brainfuck, tiny, Lua, cee (typed, C-like, with structs, pointers &x *p and new/delete), Python-like |
| 20 | **`docs/roadmap.md`** | what is missing, and how to add it (the rest of Lua, a better collector, polymorphism, ...) |

## The `.lang` format

```
language tiny;                                // a name

tokens {                                      // optional
    skip SPACE = /[ \t\r\n]+/;                // `skip`: match and throw away
    NUMBER     = /[0-9]+/;                    // a named token
    NAME       = /[A-Za-z_][A-Za-z_0-9]*/;
}

grammar {                                     // required; the first rule is the start
    Program ::= statements:Statement*         => program;
    Statement ::= "print" value:Expr ";"      => print;
    Expr ::= left:Expr "+" right:Expr         => add      %left 5
           | left:Expr "*" right:Expr         => multiply %left 6
           | value:NUMBER                     => number
           | "(" Expr ")";                    // no label, one nonterminal: passed through
}

typing {                                      // optional: static types
    add      : $left = int, $right = int, $$ = int;
    multiply : $left = int, $right = int, $$ = int;
    number   : $$ = int;
}

semantics {                                   // optional
    program  { $statements }                  // a statement action: { Core statements }
    print    { print($value); }
    add      => $left + $right;               // an expression action: => Core expression;
    multiply => $left * $right;
    number   => @int(value);
}

%%                                            // optional: the program
print 1 + 2 * 3;
```

**Tokens.** Every `"literal"` used in the grammar is a token automatically.
Named tokens are regular expressions: literal bytes, `.`, `[a-z]`, `[^...]`,
`\d \w \s`, escapes like `\n \/ \.`, and `|`, `*`, `+`, `?`, `( )`. The longest
match wins. If two rules match the same length, literals beat named tokens,
and named tokens are tried in the order they are listed.
`@indentation(NEWLINE, INDENT, DEDENT);` turns on a lexer hook for languages
whose blocks are indented, like Python (see `src/omni/lexer/lexer.hpp`).
A named token may also be a `"literal"`, or a hook written in C++ for tokens
no regex can describe: `LONG = @lua_long_bracket;` (Lua's `[==[ ]==]`) or
`skip COMMENT = @nested("{-", "-}");` (see `src/omni/lexer/hooks.hpp`).

**Lexer modes.** Rules can be grouped into modes, as in flex, and a rule can
change the mode after it matched: `-> push(NAME)`, `-> pop` or `-> NAME`.
Only the rules of the current mode apply. A literal of the grammar can be
given an action too: `"}" -> pop;`. This is how cee reads `/* */` comments
and how Python's f-strings switch between text and code:

```
tokens {
    FSTRING_START = /f"/ -> push(fstring);
    "{" -> push(default);           // in code, braces nest...
    "}" -> pop;                     // ...so this "}" ends exactly its "{"
    mode fstring {
        FSTRING_END  = "\"" -> pop;
        FSTRING_TEXT = /[^"{}\\\n]+/;
        "{" -> push(default);       // {expression} inside the string
    }
}
```

**Grammar.** `A ::= alt | alt ... ;` where each alternative is a sequence of
elements:
- `name:Symbol` gives a child a name for the semantics; the name is optional.
- `Symbol*`, `Symbol+`, `Symbol?` are zero-or-more, one-or-more and optional.
- `{Symbol ","}*` and `{Symbol ","}+` are separated lists, like `a, b, c`.
- An empty alternative derives the empty string.
- `=> label` names the alternative.
- `%left N`, `%right N`, `%nonassoc N` and `%prec N` resolve ambiguities between operators. A higher N binds tighter.

**Semantics.** One action per label:
- `label => expression;` for constructs that produce a value.
- `label { statements }` for constructs that are executed.

Templates are written in Core and may contain holes:

| hole | meaning |
| ---- | ------- |
| `$child` | the translation of a named child; a list child expands to all its elements, as statements, call arguments or parameters |
| `@int(child)` | a token's text as an integer constant |
| `@text(child)` | a token's text as a string constant |
| `@string(child)` | a quoted string-literal token, unquoted and unescaped |
| `@var(child)` | the user variable named by a token; in `fun` parameters, a list of tokens gives one parameter each |
| `@global(child)` | the same, but if no such variable is declared, the global variable (Lua's rule) |
| `@local(child)` | as an assignment target: Python's rule, a variable of the enclosing function (a global at the top level) |
| `@var("name")`, `@global("name")`, `@local("name")` | a user variable with a fixed name (Lua's `self`) |
| `fun ($params) {..}` | one parameter per element of a list child; each element's action must give `@var(...)` |

**Core** in brief:
- statements: `var x = e;` `x = e;` `a[i] = e;` `if (e) {..} else {..}` `while (e) {..}` `break;` `return e;` `{..}`
- expressions: `nil` `true` `false` numbers, strings, `t[k]` `t.name` `f(args)`, `fun (a, b) {..}`, `fun loose (a, b) {..}`
  (missing arguments are nil), and `do {..} in e` (statements, then a value)
- operators: `+ - * / % == != < <= > >= && || ! -`. `&&` and `||` return the deciding operand.
- builtins: `print write putc getc array list push table keys len str type pow error`, and for
  manual memory `manual free copy` (use after free and double delete are caught, leaks are counted)

Details are in `src/omni/core/core_ast.hpp`, and `docs/backend.md` explains
closures and the garbage collector.

**Typing.** `label : clause, clause, ...;` where a clause is `a = b` (unify:
"found a, expected b"), `scope`, `declare(name, T)`, `^attr := T` (set an
inherited attribute for the subtree) or `before clause` (run it before the
children). Types are `$$` (this node), `$child`, `?x` (a fresh variable),
`^attr`, `lookup(name)` and constructors like `int`, `array(?e)` or
`fn($params) -> $ret`. For structs: `type(name)` (a constructor named by a
token), `lookup(name in type)` (a separate namespace), `declare(^owner.name, T)`
and `$object.field` (the field table). `docs/typing.md` explains all of it.

## Project layout

```
nobcpp.cpp, nobcpp.hpp   build script and build tool
src/omni/                the library
  support/               source files, locations, errors
  lexer/                 regex engine and lexer
  grammar/               grammar representation
  earley/                Earley and LRE recognizers, LR(0) automaton, parse-tree builder
  langfile/              reading .lang files
  core/                  the Core intermediate language
  semantics/             lowering parse trees to Core
  typing/                types, unification, the type checker
  vm/                    values, heap and GC, bytecode, compiler, virtual machine
src/cli/                 the omni command line tool
tests/                   a tiny test framework and the tests
examples/                brainfuck/, tiny/, lua/, cee/, python/, thesis/ (grammars from Earley's thesis)
docs/                    earley.md, backend.md, typing.md, roadmap.md
```

## References

- Jay Earley, *An Efficient Context-Free Parsing Algorithm*, PhD thesis, Carnegie-Mellon University, 1968.
- John Aycock, R. Nigel Horspool, *Practical Earley Parsing*, The Computer Journal 45(6), 2002. The nullable fix.
- Joop Leo, *A general context-free parsing algorithm running in linear time on every LR(k) grammar without using lookahead*, Theoretical Computer Science 82, 1991.
- Philippe McLean, R. Nigel Horspool, *A Faster Earley Parser*, CC 1996. LR(0) states instead of items; see `docs/earley.md`, section 8.
- Ken Thompson, *Regular Expression Search Algorithm*, CACM 11(6), 1968.
- John McCarthy, *Recursive Functions of Symbolic Expressions and Their Computation by Machine*, CACM 3(4), 1960. Mark and sweep.
- Donald E. Knuth, *Semantics of Context-Free Languages*, Mathematical Systems Theory 2(2), 1968. Attribute grammars.
- J. Alan Robinson, *A Machine-Oriented Logic Based on the Resolution Principle*, JACM 12(1), 1965. Unification; see `docs/typing.md`.
- Robert Nystrom, *Crafting Interpreters*, 2021. Closures (chapter 25) and garbage collection (chapter 26) in a bytecode VM.
