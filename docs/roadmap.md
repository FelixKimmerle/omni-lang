# Roadmap

What exists, what is missing for languages like Lua, C and Python, and how
each missing piece fits into the current design. The items are roughly in the order in
which they should be built.

## Done (milestone 1)

- Lexer generated at run time from regular expressions (Thompson NFA, maximal munch).
- Earley recognizer for arbitrary context-free grammars, with the Aycock–Horspool nullable fix and Leo's right-recursion optimisation.
- Parse forest (items + links), extraction of one tree, and precedence/associativity filters.
- `.lang` files with tokens, grammar (with `* + ?`), semantics and an optional embedded program.
- Core IR, lowering by template instantiation, compiler to stack bytecode, VM.
- Brainfuck and a small imperative language run end to end. The grammars from Earley's thesis parse.

## Done (milestone 2)

- McLean & Horspool's LRE recognizer: lazily built LR(0) automaton (with the nullable fix inside the closure), sets of ⟨state, origin lists⟩ tuples, combined with Leo's optimisation. It is the default; `--earley` selects the reference chart. See `docs/earley.md`, section 8.
- The tree builder reads any recognizer through `ParseForest::derivations`.

## Done (milestone 3)

- Core: functions and closures (`fun`, `return`, calls of values, capture analysis with boxed variables), `nil`, booleans, tables, `break`, block expressions `do { ... } in e`, value-returning `&&`/`||`, globals via `@global`, `fun loose`.
- The VM: call frames, a mark-and-sweep garbage collector for arrays, tables, closures and cells, builtins as values.
- Grammars: separated lists `{X ","}*` and `{X ","}+`. Templates: list children as call arguments and `fun` parameters.
- `examples/lua/`: a Lua subset with closures, recursion, tables, methods, numeric `for`, `elseif` and `break`.

## Done (milestone 4)

- A `typing` section: an attribute grammar with the synthesized type `$$`, inherited attributes `^name`, scopes, `declare`/`lookup`, and a checker that solves the equations by unification (union-find, occurs check). See `docs/typing.md`.
- `examples/cee/`: a statically typed, C-like language (typed functions, `int bool string void auto`, arrays, `for`, `+=`, `++`) with type inference for `auto` and type errors before the program runs.
- A lexer hook `@indentation(NEWLINE, INDENT, DEDENT)`, and `examples/python/`: a Python-like language with significant indentation, `def`, `lambda`, lists, dicts, `for ... in`, and Python's scoping rule (Core's new `@local`).
- Core: `fun ($params)` with a list of nonterminals, statement templates starting with `$x[...]`, and the builtins `list`, `push` and `error`.

## Done (milestone 5)

- cee: structs (by value, copied on assignment, nested), pointers `T*`, `new T`, `new T[n]`, `delete`, `null`, `p->f`. Arrays and pointers are one type, as after C's array decay.
- Manual memory in the VM: `manual`, `free` and `copy`, tombstones that catch use after free and double delete, and leak counting (`HeapStats::leaked`, a warning in the CLI). See `docs/backend.md`, section 5.
- Typing: constructors named by tokens (`type(name)`), namespaces (`lookup(name in type)`), and struct fields (`declare(^owner.name, T)`, `$object.field`). See `docs/typing.md`, section 7.

## Done (milestone 6)

- Lexing with a lazily built DFA (subset construction, `src/omni/lexer/dfa.hpp`): about 17 times faster on a large Lua file (370 ms to 22 ms).
- Tree building with cons lists for children, an open-addressing memo table and reused buffers (`src/omni/earley/parse_tree.cpp`), and a per-set index of completed items in LRE: about 4 times faster (2.2 s to 0.55 s).
- Lexer modes with a mode stack (`-> push(m)`, `-> pop`, `-> m`) and hooks written in C++ (`@lua_long_bracket`, `@nested`), see `src/omni/lexer/lexer.hpp` and `hooks.hpp`. Used for Lua's long strings and comments, cee's `/* */` comments and Python's f-strings.

- Pointers in Core and the VM: `&x`, `&a[i]`, `&s.f`, `*p` and `*p = v`, as (base, key) pairs. A variable whose address is taken lives in a cell, like a captured one. cee uses them for `&`, `*`, `->`, `new` and arrays. See `docs/backend.md`, section 5.

## 1. The rest of Lua

What `examples/lua/lua.lang` still lacks, roughly by how much Core has to
change:

- **Generic `for` and `pairs`/`ipairs`**: needs an iterator protocol. The
  simplest form is a builtin `next(t, k)` that returns the key after `k`, plus a
  template that loops until it returns nil. Lua's `for k, v in pairs(t)` also
  needs two loop variables, which is easy with a `do ... in` block.
- **Multiple assignment, multiple results, varargs**: `local a, b = f()`.
  Values would need a "multiple values" form on the stack, as in Lua's VM. A
  cheaper approximation returns a table and unpacks it in the template.
- **Floating-point numbers**: a `double` alternative in `Value`, with Lua's
  rules for mixing integers and floats.
- **Metatables**: `__index` and `__add` and friends. Index and arithmetic
  instructions would check for a metatable before failing. This is the
  most interesting step, because it makes the VM's own operators
  extensible.
- **The string library**: `string.sub`, `string.format`, ... as builtins.

None of these change the parser or the template mechanism. They are
additions to Core and the VM, which is where the design wants such work to
go.

## 2. Memory: a better collector, and more of C

The collector is a simple stop-the-world mark-and-sweep. The textbook
next steps, in order of payoff: a *generational* collector (most objects
die young, so collect the young ones often and cheaply), and *incremental*
marking (spread a collection over many small steps, so long pauses do not
occur). *Crafting Interpreters*, chapter 26, and *The Garbage Collection
Handbook* (Jones, Hosking, Moss) cover both.

**More of C's memory model for cee.** Manual memory, structs and pointers
(`&`, `*`, `->`) exist (milestones 5 and 6). What is missing:

- **Automatic storage that really ends.** Today automatic variables,
  structs and arrays are garbage-collected, so returning `&local` is
  harmless. Marking a function's automatic objects (and address-taken
  cells) as freed when it returns (a list per call frame) would make that
  the dangling pointer it is in C, caught by the same tombstones.
- **Pointer arithmetic** (`p + 1`). The VM half exists: a pointer is
  already (base, key), and `&p[1]` is p + 1. What is missing is typing:
  `+` would have to mean two things (int + int, ptr + int), which needs
  overloading in the type system (section 3).
- **In-place struct assignment.** `*p = s` replaces the struct value at the
  place p names. A pointer to a *field* of the old struct (`&p->x`, taken
  earlier) still points into the old struct. C copies the bytes into the
  same memory instead; cee would need a `copy_into` builtin.

## 3. Types: what comes next

The `typing` section (`docs/typing.md`) checks monomorphic types. The next
steps, roughly in order:

- **Let-polymorphism** (Hindley–Milner): `declare` generalises the free type
  variables of a declaration, and `lookup` instantiates them with fresh
  variables. That gives generic functions and makes the type checker
  powerful enough for an ML-like example language.
- **An error type** that unifies with everything, so that the checker can
  continue after the first error without a cascade of follow-up messages.
- **Hoisting:** an optional first pass that declares all functions of a
  scope, so that cee can have mutual recursion without prototypes.
- **Types for the backend:** the checker knows that `a + b` adds two ints.
  The compiler could use that to emit a specialised `AddInt` instruction
  without the type tests the VM makes today.

## 4. Smaller things

- **Better ambiguity reports:** show the two competing trees, not just the rule.
- **Error recovery:** after a syntax error, skip to a synchronising token (for example `;`) and continue, to report more than one error per run.
- **Incremental re-parsing:** Earley sets are built left to right, so after an edit only the sets from the edit position onward need rebuilding. This is the property that suits Earley to the *extensible languages* section XVII of the thesis talks about.
- **Optimisations on Core:** constant folding, and in the VM superinstructions such as `IncLocal` for the Brainfuck loops.
- **Explicit-stack tree building:** the tree builder is recursive (the clearest form). The code runs it on a large stack (`run_with_large_stack`). An explicit work stack would remove that dependency.
