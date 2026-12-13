# Static types: attribute grammars and unification

The `typing` section of a `.lang` file adds a static type system to a
language. omni checks every program before it runs, and a program with a
type error never runs. This document explains the idea behind the section,
the algorithm that checks it, and its limits. The code is in
`src/omni/typing/` (start with `typing_rules.hpp`), and the C-like example
language `examples/cee/cee.lang` uses everything described here.

## 1. Why the grammar is the right place

A type checker answers, for every expression of a program, "what kind of
value will this produce?", without running it. It then rejects programs in
which the answers do not fit together: `if (1)` where a `bool` is needed, or
`f(true)` where `f` takes an `int`.

The answers depend on the structure of the program, and that structure is
the parse tree. So the rules belong next to the grammar: for each
alternative, a few equations between the types of the node and its
children. This is Knuth's idea of an **attribute grammar** (1968). Each node
of the tree carries *attributes*, and each grammar rule says how the
attributes of a node relate to those of its neighbours:

```
add  : $l = int, $r = int, $$ = int;      // Exp ::= l:Exp "+" r:Exp => add
less : $l = int, $r = int, $$ = bool;     // Exp ::= l:Exp "<" r:Exp => less
if   : $cond = bool;                      // Stmt ::= "if" "(" cond:Exp ")" ... => if
```

`$$` is the type of the node itself, and `$l` is the type of its child `l`.
The semantics section uses the same labels, so a language definition reads
rule by rule: the syntax, what it means, and how it is typed.

## 2. Two directions: synthesized and inherited

**Synthesized** attributes flow *up* the tree. The type of `a + b` is
computed from below: the children's types determine the parent's.
`$$` is omni's synthesized attribute.

**Inherited** attributes flow *down*. The classic example is `return`. Whether
`return x;` is correct depends on the function the statement is in, which
may be many levels up:

```
int f(int n) {          function: sets ^ret := int
    while (n > 0) {
        if (n == 3) {
            return "three";      return_value: $value = ^ret  →  found string, expected int
        }
    }
}
```

In omni a node sets an inherited attribute with `^name := type`, and any
node below it reads it as `^name`. If several ancestors set it, the nearest
one wins, which matches nested functions. Reading an attribute that no
ancestor set is an error ("^ret is not set here").

The **environment**, the set of declared names, is the third attribute.
It flows down *and* sideways: a declaration is visible to everything after
it in the same block. It has its own clauses because it needs a particular
shape (a stack of scopes):

| clause | meaning |
| ------ | ------- |
| `scope` | the children of this node get a new, innermost scope |
| `declare(name, T)` | add the token child `name` with type `T` to the innermost scope |
| `lookup(name)` | (a type) the type of the nearest declaration of `name` |

## 3. Types, variables and unification

A type is a **term**: a constructor applied to argument types. Examples are
`int`, `array(int)` and `fn(int, bool) -> int`. The arrow form is the
constructor `fn` with three arguments, the last one marked as the result. The
names mean nothing to omni: a language may invent `ptr(T)` or `map(K, V)`.

Not every type is known when a rule is checked, so terms may also contain
**type variables** `?1, ?2, ...`, meaning "some type, to be found out". Every
node's `$$` starts as a fresh variable. A clause `a = b` does not *compute*
anything: it adds the **equation** a = b, and the checker solves it right
away with **unification** (Robinson, 1965):

```
unify(a, b):
    a, b := representatives of a and b      (follow the bindings)
    if a and b are the same:     done
    if a is a variable:          bind a to b   (after the occurs check, §4)
    if b is a variable:          bind b to a
    if both are constructors with the same name, arrow flag and argument count:
                                 unify their arguments pairwise
    otherwise:                   type error: "found a, expected b"
```

**A worked example.** In cee:

```
auto count = 0;
count++;
bool big = count > 10;
```

| node | clause | equation | effect |
| ---- | ------ | -------- | ------ |
| `auto` | (none) | | `$t` of the declaration is a fresh variable, say ?7 |
| `0` | `int_literal : $$ = int` | ?8 = int | ?8 ↦ int |
| `auto count = 0` | `var_init : $init = $t, declare(count, $t)` | ?8 = ?7 | ?8 is int, so ?7 ↦ int; declares count : ?7 |
| `count++` | `increment : lookup(count) = int` | ?7 = int | already true |
| `count > 10` | `greater : $l = int, $r = int, $$ = bool` | ... | the comparison is bool |
| `bool big = ...` | `var_init` | bool = bool | fine |

Information flowed *up* from the literal, *sideways* through the environment,
and into a variable that no annotation mentioned. That is type inference.

**Union-find.** Bindings are stored as pointers from a variable to its
binding (`TypeStore::find`). A chain ?7 → ?8 → int is followed to its end,
the *representative*. Path compression makes every variable on the way
point straight at the end, so chains stay short. This is the classic
union-find structure from algorithms courses, here with constructors as
the roots.

**One equation for a whole call.** A call needs to check the number of
arguments, the type of each argument and the result. In cee that is one
clause:

```
call : fn($args) -> $$ = lookup(f);
```

`$args` is a list child, and inside constructor arguments it expands to the
types of all its elements. So `f(1, x)` produces the term
`fn(int, ?x) -> ?node`. Unifying it with f's declared type checks the
arity (the argument counts must match), each argument, and binds the
call's own type to f's result type.

## 4. The occurs check

Unifying `?a` with `list(?a)` would need a type that contains itself:
`list(list(list(...)))`. No finite term is such a type. Before binding a
variable, `unify` therefore checks that the variable does not occur inside
the other term, and reports "infinite type" otherwise. Real programs hit
this rarely (in ML it happens with `fun f x = f`), but without the check
the store would contain a cycle and printing the type would never end.

## 5. The order of the walk

The checker visits the tree once, depth first, left to right. For each node
whose label has clauses it does:

1. run the `before` clauses;
2. open a scope if the node has `scope`;
3. set the node's inherited attributes (`^name := ...`);
4. visit the children;
5. remove the attributes and close the scope;
6. run the remaining clauses (unifications and declarations).

The order decides what is visible where:

- `var_init : $init = $t, declare(name, $t)` declares the variable in step 6,
  after the initialiser was checked in step 4. So in `int x = x;` the right
  side means an *outer* x, the same rule Core's `var` follows at run time.
- A function must be visible in its own body, for recursion. So it declares
  itself in step 1: `function : before declare(name, fn($params) -> $ret), ...`.
  The parameter and result types are still unsolved variables at that
  point. They get solved in step 4, when the Type children are visited, and
  every use of the function sees the solution because bindings are permanent.
- Equations need not be solved in any particular order. Unification is
  order-independent in its result (though not in *which* clash it reports
  first).

## 6. Error messages

A clause `a = b` reads "found a, expected b", and the error points at `a`'s
node when `a` is a child (otherwise at the node itself). So write the thing
the programmer wrote on the left:

```
return_value : $value = ^ret;     // found string, expected int   (points at the value)
if           : $cond = bool;      // found int, expected bool     (points at the condition)
```

Unsolved variables are named `?a, ?b, ...` in messages:
`found fn(int) -> ?a, expected fn(int, int) -> int` says "you called it with
one int; it takes two". `--dump-types` prints the whole tree with the
type of every node.

## 7. Structs: fields and namespaces

Structs need two things the clauses so far cannot express: types whose
*names come from the program*, and a table of *fields*. cee's typing
section does it in four lines:

```
struct            : before declare(name in type, type(name)), ^owner := type(name);
field_declaration : declare(^owner.name, $t);
struct_type       : $$ = lookup(name in type);
member            : $$ = $object.field;
```

- `type(name)` is a constructor whose name is the text of a token. For
  `struct Point {...}` it is the type `Point`. Two structs are the same
  type exactly when they have the same name (C's *nominal* typing).
- `in type` puts the name in a separate **namespace**. C keeps struct names
  apart from variable names, so `Point Point;` is a legal (if confusing)
  declaration. The struct is declared `before` its fields, so a field can
  refer to it: `Node* next`.
- `^owner := type(name)` tells each field which struct it belongs to, the
  same inherited-attribute trick as `^ret` for `return`.
- `declare(T.field, type)` adds an entry to the **field table**, which maps
  (constructor name, field name) to a type. `T.field` as a term reads it.

Reading a field needs to know *which* struct the object is, so the type of
`$object` must already be solved. For `p->x` the rule says
`arrow : $pointer = ptr(?s), $$ = ?s.field`: the first equation solves `?s`
from p's declared type, and the second looks the field up in it. If the type
is still unknown (`auto q = null; q->x`), the checker says so: "the type is
not known here (it is ?a)". This is a real limit of checking in one pass.
Languages with field access on inferred types (OCaml records, Rust) either
require the type to be known at that point too, or delay such constraints
until more is known.

## 8. Limits, and what would lift them

- **No polymorphism.** A declared name has *one* type. An identity function
  `T id(T x)` would need a type that is generalised when the function is
  declared and copied (*instantiated*) with fresh variables at each use. That is
  the "let" of Hindley–Milner type inference (Milner, 1978, Algorithm W),
  and adding it to `declare`/`lookup` is a well-defined next step (see
  `docs/roadmap.md`). A fresh variable `?e` in a rule is a small version of
  this already: `length : $array = array(?e), $$ = int` lets `len` take
  arrays of any element type, because every `len(...)` node gets its own `?e`.
- **No subtyping or overloading.** Unification asks for *equal* types, so
  `int` cannot silently become `float`, and `+` cannot mean both addition
  and concatenation in a typed language unless the rule picks by syntax.
- **Declaration before use.** The walk is a single left-to-right pass, so
  cee has no mutual recursion. Prototypes, or a first pass that declares all
  functions, would fix it.
- **No loops over lists in clauses.** A clause can say "the types of all
  elements" only as constructor arguments. To say "every element has the
  same type", cee's initialiser lists use a left-recursive rule instead of
  `{Exp ","}+`, so each element is a node with its own clause.
- **The first error stops the check.** Continuing after an error would need
  an "error type" that unifies with everything, so that one mistake does
  not cause a cascade of follow-up messages.

## References

- Donald E. Knuth, *Semantics of Context-Free Languages*, Mathematical Systems Theory 2(2), 1968. Attribute grammars.
- J. Alan Robinson, *A Machine-Oriented Logic Based on the Resolution Principle*, JACM 12(1), 1965. Unification.
- Robin Milner, *A Theory of Type Polymorphism in Programming*, JCSS 17, 1978. Algorithm W.
- Benjamin C. Pierce, *Types and Programming Languages*, MIT Press, 2002. Chapter 22, type reconstruction.
