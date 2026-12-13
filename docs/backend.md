# From parse tree to running program

This document explains everything after parsing: the Core language, how
semantic templates turn a parse tree into Core, how Core is compiled to
bytecode, and how the virtual machine runs it.

## 1. Why an intermediate language?

The goal is that one framework compiles arbitrary languages. The obvious
design ("let each language's semantics emit bytecode") would make every
language definition responsible for jump offsets, stack discipline and
variable slots. These are the most error-prone parts of a compiler, and they
would be repeated in every `.lang` file.

Instead omni puts a small, fixed language in the middle:

```
parse tree ──(per language: templates)──▶ Core ──(once: compiler)──▶ bytecode ──(once: VM)──▶ run
```

A language definition only maps constructs onto Core. This is the same
idea as *desugaring* in Racket or Haskell, or "lowering to an IR" in LLVM
frontends: the frontend translates into a smaller language it trusts, and
the backend never sees the source language.

How big should the core language be? It must be *expressive enough* that
every language can be mapped onto it without contortions, and *small enough*
that the compiler and VM stay simple. Core has variables, `if`, `while`,
`break`, functions with closures, and the values nil, booleans, integers,
strings, arrays and tables. That covers Brainfuck, a small C-like language
and a Lua subset (`examples/`).

**One memory model for all.** Core deliberately fixes the memory model:
values are either plain (numbers, booleans, nil, immutable strings) or
references to objects on a garbage-collected heap (arrays, tables,
closures). Almost every dynamic language (Lua, Python, JavaScript, Ruby,
Scheme) uses exactly this model, so it maps onto Core directly. A language
definition never deals with allocation or freeing. A language with manual
memory and pointer arithmetic (C) would need a second model, a flat block
of bytes with load/store. That is a different Core, not a template trick.

## 2. Templates and lowering

A semantic action is Core code with holes:

```
loop { while (tape[ptr] != 0) { $body } }
add  => $left + $right;
```

When the `.lang` file is loaded, each template is parsed once into a Core
syntax tree in which the holes are special nodes (`Splice`, `Intrinsic`), and
then checked:
- Does every `$child` exist?
- Is it a token where a subtree is required?
- Is it a list where a single expression is required?

Most mistakes in a language definition are therefore reported at load time,
before any program is parsed.

**Lowering** (`semantics/lowering.cpp`) walks the parse tree top-down. For
each node it copies the node's template and replaces every hole with the
lowering of the named child. That is essentially macro expansion on trees.

A hole can be in **expression position** (`$left + $right`) or **statement
position** (`{ $body }`), and the child's action can produce an expression or
statements. Three of the four combinations make sense:

| | child action `=> expr;` | child action `{ stmts }` |
| --- | --- | --- |
| hole in expression position | the expression | **error** (reported with both locations) |
| hole in statement position | an expression statement | the statements, spliced in place |

A **list** child (from `Command*` or `{Exp ","}*`) expands into all of its
elements, one after another:

- in statement position, as statements: `$commands` expands a whole
  Brainfuck program;
- as a call argument, as arguments: `$f($args)` for Lua's `f(a, b, c)`;
- as `fun` parameters, a list of tokens with `@var`: `fun (@var(params)) { ... }`.

**Templates may refer to their enclosing templates' variables.** Lua's table
constructor shows why this is useful:

```
table      => do { var t = table(); var n = 1; $fields } in t;
positional { t[n] = $value; n = n + 1; }
named      { t[@text(k)] = $value; }
```

The field actions use `t` and `n`, which the constructor's template
declares. Because Core is lexically scoped, this works even for nested
constructors: the inner `do` block declares its own `t` and `n`, which hide
the outer ones until the block ends.

**Hygiene.** Templates use their own variables (`tape` and `ptr` in Brainfuck).
If a user program declared a variable `tape`, a naive expansion would mix the
two up. This is the classic macro hygiene problem. omni solves it very simply:
user variables (`@var(name)`) are renamed to `u:name`. Templates cannot write
names containing `:`, so the two namespaces never meet. (Full hygiene, as in
Scheme's `syntax-rules`, would also rename template variables per expansion.
We do not need that because every template variable here is meant to be
shared, like the Brainfuck tape.)

**Globals.** `@var(x)` must refer to a declared variable, so a typo is a
compile-time error. Lua instead says that an undeclared name is a *global*,
looked up at run time. `@global(x)` gives that rule: it is the local `x` if
one is declared, and otherwise the global `x`. That is how Lua's
`function f() ... end` can call a `g` defined further down the file.
`@var("self")` and `@global("print")` name a user variable directly,
without a token.

**Python's rule.** Python has no declarations at all: an assignment `x = 1`
inside a function makes `x` a variable of that *whole* function, even in
lines before the assignment. `@local(x)` implements this as an assignment
target. The compiler collects all `@local` targets of a function body
(`core::assigned_locals`, which does not look into nested functions) and
declares them at the start of the function, initialised to nil. At the top
level, `@local(x)` is the global `x`. Reads use `@global(x)`, so a function
that only reads `x` sees the global, and a nested function that reads an
outer function's local captures it as a closure would.

**Parameters from nonterminals.** In cee a parameter is `int n`, a node of
its own, not a token. `fun ($params) { ... }` splices a list child into the
parameter list, and each element's action must translate to a variable
(`param => @var(name);`). The compiler rejects anything else.

**Locations.** Every Core node created during lowering receives the source
location of the parse-tree node it came from. That is why a division by zero
at run time is reported at the right line of the *user's* program.

Try `omni examples/tiny/tiny.lang examples/tiny/fib.tiny --dump-core`.
Binary expressions are printed fully parenthesised, so you can see the effect
of the precedence annotations.

## 3. Compiling Core to bytecode

The VM is a **stack machine**. Instructions pop their operands from a value
stack and push their result. Generating code for an expression tree is then a
post-order walk: first the code for the operands, then the instruction for the
operator.

```
x = a + 2 * b          LoadLocal a
                       Const 2
                       LoadLocal b
                       Mul
                       Add
                       StoreLocal x
```

**Variables** are resolved at compile time to numbered slots. The compiler
keeps a stack of scopes (maps from name to slot). A `var` adds to the
innermost scope, a block pushes and pops a scope, and a lookup searches from
the innermost scope outwards. Every declaration gets its own slot in the
frame of its function, so the VM never deals with names. An undeclared
variable is a compile-time error. The exceptions are globals from
`@global`, which are looked up by name at run time.

**Control flow** becomes jumps. A forward jump (to the `else` branch, out of a
loop) is emitted before its target is known: the compiler emits it with a
placeholder and fills in the target later. This is called *backpatching*
(`patch_to_here` in `compiler.cpp`). `break` is a forward jump to the end of
its loop:

```
while (c) { body }        start: <c>
                                 JumpIfFalse end      ← patched when `end` is known
                                 <body>
                                 Jump start
                          end:
```

`&&` and `||` short-circuit: the right side is skipped when the left side
already decides the result. As in Lua and JavaScript, they return the
deciding operand (`nil || 5` is 5), so `x = x || default` works.

`--dump-bytecode` shows the result, with variable names next to their slots.

## 4. Functions and closures

`fun (a, b) { ... }` is an expression whose value is a function. A function
can use variables of the code around it, even after that code has returned:

```
var make_counter = fun () {
    var count = 0;
    return fun () { count = count + 1; return count; };
};
```

**Prototypes and frames.** The compiler turns every `fun` into a separate
*prototype* with its own code and local slots. Function 0 is the main
program. At run time `Call` pushes a *frame* (prototype, program counter,
local slots) and `Return` pops it. The VM loop itself never recurses, so
deep recursion in a program costs heap memory, not C++ stack.

**Captured variables live in cells.** `count` above outlives the frame of
`make_counter`, so it cannot live in that frame. A variable that some inner
function uses is *boxed*: its slot holds a **cell**, a small heap object
holding the value. The closure created by `MakeClosure` keeps pointers to
the cells it needs, and both functions see every assignment. A first
compiler pass, the *capture analysis*, finds exactly the variables that need
a cell, so all others stay plain slots. `--dump-bytecode` shows it:

```
function 1: function at line 1 (0 parameters)
    0  Const 0
    1  NewCell u:count (slot 0)          ← count is boxed
    2  MakeClosure function 2
    3  Return
function 2: function at line 3 (0 parameters; captures count)
    0  LoadCapture count (capture 0)
    ...
```

Executing `var` again creates a new cell. A closure created in a loop body
therefore captures *that iteration's* variable, which is what programmers
expect (JavaScript's `var` famously gets this wrong; its `let` gets it
right). Lua's own compiler uses a cleverer scheme ("upvalues" that point
into the stack until their scope ends, then move into the heap); boxing
gives the same behaviour and is easier to follow.

**Arity.** Calling a function with the wrong number of arguments is an
error, unless it was written `fun loose (...)`: then missing arguments are
nil and extra ones are ignored, as in Lua and JavaScript. The language
definition chooses.

## 5. The virtual machine and its heap

`vm/vm.cpp` is the textbook fetch-decode-execute loop: read the instruction
at `pc` of the current frame, advance `pc`, and `switch` on the opcode.

Values (`vm/value.hpp`) are a `std::variant`. Plain values (nil, booleans,
integers) are stored inline, and strings are reference-counted. Arrays,
tables, closures and cells are objects on the VM's **heap**
(`vm/heap.hpp`), managed by a **mark-and-sweep garbage collector**:

1. **Mark.** Starting from the *roots* (the value stack, every frame's locals
   and closure, and the globals), mark everything reachable by following
   references inside objects.
2. **Sweep.** Free every object that was not marked.

Reference counting (`std::shared_ptr`) cannot do this. A recursive closure
holds the cell that holds the closure, and a table may contain itself, so
every member of the cycle keeps the next one alive forever. Tracing finds
the whole cycle unreachable and frees it. The collector runs when the number
of objects doubles since the last collection, and only *between*
instructions. At that point every live value is in a root, so C++ temporaries
inside an instruction can never be freed under its feet. The tests run the
Lua demo with `gc_stress` (collect before every instruction) under the
address sanitizer, which would catch a forgotten root.

**Manual memory on top of a collector.** C-like languages free memory
explicitly. Three builtins support that (`vm/value.hpp`, MANUAL MEMORY):

- `manual(x)` marks an array or table as allocated with `new`;
- `free(x)` releases its contents and turns the object into a **tombstone**
  that remembers where it was freed;
- `copy(x)` gives struct values their value semantics (see below).

Every access to an array or table first checks for a tombstone. So a
dangling pointer, which is undefined behaviour in C, here gives
"use after free: this memory was deleted at prog.cee:12:5". The same check
catches double deletes and deletes of memory that never came from `new`.
The collector still runs underneath. It frees a tombstone once nothing
refers to it, and when it sweeps a manual object that was never freed, it
counts a **leak**. Leaks still allocated at the end are counted too, and
the CLI prints "warning: memory leak". This is a design point between C (no
checks) and Java (no `delete`): the program manages its memory, and the VM
checks that it does so correctly. Tools like Valgrind and AddressSanitizer
do the same for real C, at a much higher cost.

**Pointers.** The VM has no flat memory with numeric addresses, so a C
pointer cannot be a number. Instead a pointer names a *place*: it is a pair
(base, key) of an array, table or cell and a position in it
(`vm/value.hpp`, POINTERS).

| Core | pointer | what `*p` is |
| ---- | ------- | ------------ |
| `&a[2]` | (the array a, 2) | `a[2]` |
| `&s.x` | (the table s, "x") | `s.x` |
| `&v` | (v's cell, 0) | the variable v |

Five instructions implement them: `AddressLocal`, `AddressCapture` and
`AddressIndex` make pointers, `Load` and `Store` read and write through
them. `p[i]` on a pointer into an array reads element key + i, which is
C's pointer indexing, so `new T[n]` can return a pointer to element 0 and
`p[3]` works as in C.

Pointers to *variables* need one more idea. A variable normally lives in a
slot of its function's frame, and a slot has no identity that a pointer
could hold. Closures had the same problem (section 4), and the solution
carries over: when the compiler's first pass sees `&x`, it treats x like a
captured variable and puts it into a **cell**. `&x` is then a pointer to
the cell, and every use of x reads the cell, so the two always agree. C
compilers make the same decision for the same reason: a variable whose
address is taken ("escapes") cannot stay in a register.

A pointer keeps its base alive, so it never points into memory the
*collector* reused. It can point into memory the *program* deleted; using
it is then a use after free, caught by the tombstone check.

**Struct values.** In C, `Point b = a;` copies the struct. Core tables are
references, so cee wraps every assignment, argument and returned value in
`copy(...)`. `copy` duplicates a table that is *not* manual, recursing into
its fields, so embedded structs are copied too. It returns everything else
unchanged, in particular pointers. The semantics actions cannot see types,
so `copy` decides at run time; for numbers it is a cheap no-op.

Every instruction carries the source location the compiler recorded, so
runtime errors (wrong operand types, index out of range, division by zero,
calling a non-function) point into the program:

```
prog.tiny:2:11: error: runtime error: '*' needs a number, got string
    2 | print a + "x" * 2;
      |           ^
```

## 6. What a language definition can and cannot express

- **Can:** any context-free syntax (with precedence annotations to resolve
  ambiguity), and any meaning that can be written as Core code built from the
  children's translations. That is a *syntax-directed translation*, the model
  behind yacc actions and attribute grammars with synthesised attributes.
  With functions, closures and tables in Core, this covers the core of
  dynamic languages: `examples/lua/lua.lang` is about 150 lines.
- **Cannot (yet):**
  - Syntax that is not context-free, beyond indentation (which a lexer hook
    handles, see `lexer/lexer.hpp`): Lua's `[==[ long strings ]==]`, C's typedef names.
  - Anything Core cannot do: floating-point numbers, multiple return values, varargs, coroutines.

  Information that flows *down* or *sideways* in the tree is no longer a
  limit for *checking*: the typing section (`docs/typing.md`) has inherited
  attributes and an environment. The *translation* itself is still purely
  synthesized. Templates get what they need from below, plus the lexical
  scoping of Core.

`roadmap.md` explains how each of these can be added.
