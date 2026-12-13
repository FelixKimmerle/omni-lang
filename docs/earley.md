# Earley parsing, from the ground up

This document explains the parser in `src/omni/earley/`. It assumes you know
what a context-free grammar is. It does not assume you know any parsing
algorithm.

## 1. Why Earley?

omni reads its grammar at run time and must accept *whatever* grammar the
user writes. That rules out the parsing methods taught in most compiler courses:

- **Recursive descent / LL(k)** cannot handle left recursion (`E ::= E "+" T`
  loops forever), and needs the grammar to be massaged until every decision can be made
  by looking k tokens ahead.
- **LR(k), LALR(1)** (yacc, bison) report "shift/reduce conflicts" for every
  grammar that is not LR(k), including every ambiguous one. The user then has
  to rewrite the grammar until the conflicts go away.
- **Backtracking** parsers accept everything but can take exponential time.

Earley's algorithm (1968) accepts **every** context-free grammar, including
left-recursive, right-recursive, ambiguous, empty-rule and even cyclic ones,
and is never slower than O(n³). It also adapts to the grammar:

| grammar class | time |
| --- | --- |
| any context-free grammar | O(n³) |
| unambiguous grammars | O(n²) |
| LR(k) grammars (practically all programming languages), *with Leo's optimisation* | O(n) |

The price is a larger constant factor than a table-driven LR parser.
Sections 6 and 8 cover how omni reduces it.

## 2. Items: the parser's notes to itself

Take Earley's example grammar AE (thesis, page 3):

```
E ::= T | E "+" T
T ::= P | T "*" P
P ::= "a"
```

An **item** is a rule with a dot in its right side, plus a number called the
**origin**:

```
[ E → E "+" • T ,  0 ]
```

Read it as: *"I am trying to recognise `E "+" T`. I started at position 0,
and the part left of the dot, `E "+"`, has already been matched."* The part
right of the dot is still expected.

Positions lie *between* tokens: position 0 is before the first token,
position i is after the i-th token.

## 3. Sets and the three operations

For an input of n tokens the parser builds n+1 **sets** S0 … Sn. Si contains
every item that is consistent with the first i tokens. We start with

```
S0 = { [<start> → • E, 0] }
```

(`<start> → E` is the *augmented* start rule: the input is accepted exactly
when this rule is complete at the end.) Then we go through the sets from left
to right. While processing Si, every item triggers one of three operations,
depending on what is right of its dot:

**Predictor**: a nonterminal B is right of the dot.
`[A → α • B β, j]` in Si means "here a B should start". So for every rule
`B → γ` add `[B → • γ, i]` to Si. The origin is i, because that is where
the B begins.

**Scanner**: a terminal t is right of the dot.
`[A → α • t β, j]` in Si: if the next token (token number i) is a t, the item
can move its dot over it. Add `[A → α t • β, j]` to S(i+1).

**Completer**: nothing is right of the dot.
`[B → γ •, j]` in Si means "a complete B spans positions j to i". Every item
that was waiting for a B at position j can now move its dot past the B: for
each `[A → α • B β, k]` in **Sj**, add `[A → α B • β, k]` to Si.

The set Si is a growing work list: the operations add new items to Si while
we iterate over it, and those are processed too. An item already present is
not added again, which is what guarantees termination.

If S(i+1) is empty after Si is done, no parse can use token i: that is a
syntax error, reported exactly at that token. The terminals right of the dot
in Si are the tokens that would have been accepted, and they make the
"expected one of: ..." part of the message. The input is accepted if Sn
contains `[<start> → E •, 0]`.

### Worked example: `a + a * a`

This is the actual output of `omni examples/thesis/ae.lang --dump-chart`. The
number at the end of each line is the origin.

```
S0
    <start> → • E                         0     the initial item
    E → • T                               0     predictor (from <start> → • E)
    E → • E "+" T                         0     predictor
    T → • P                               0     predictor (from E → • T)
    T → • T "*" P                         0     predictor
    P → • "a"                             0     predictor (from T → • P)
S1   (after "a")
    P → "a" •                             0     scanner
    T → P •                               0     completer: P spans 0..1
    E → T •                               0     completer: T spans 0..1
    T → T • "*" P                         0     completer: T spans 0..1
    <start> → E •                         0     completer: E spans 0..1 (we could stop here!)
    E → E • "+" T                         0     completer: E spans 0..1
S2   (after "+")
    E → E "+" • T                         0     scanner
    T → • P                               2     predictor: a T starts at 2
    T → • T "*" P                         2
    P → • "a"                             2
S3   (after "a")
    P → "a" •                             2
    T → P •                               2
    E → E "+" T •                         0     completer: T spans 2..3, so E spans 0..3
    T → T • "*" P                         2
    <start> → E •                         0
    E → E • "+" T                         0
S4   (after "*")
    T → T "*" • P                         2
    P → • "a"                             4
S5   (after "a")
    P → "a" •                             4
    T → T "*" P •                         2     T spans 2..5
    E → E "+" T •                         0     so E spans 0..5
    T → T • "*" P                         2
    <start> → E •                         0     accepted
    E → E • "+" T                         0
```

Notice how S1 already contains `<start> → E •`: after the first `a` the input
*could* end. Notice also that left recursion (`E → E "+" T`) causes no
trouble: predicting E inside E's own prediction just finds the item already
present.

Compare this with page 15 of the thesis. Earley additionally attaches
look-ahead strings (k = 1) to items, which is why his sets list some items
several times. omni uses k = 0, like most modern Earley implementations.

## 4. Why it is fast enough

An item is determined by (rule, dot, origin). Origins range over 0..i, so a
set has O(i) items. The completer is the expensive operation: for one
completed item it may scan all O(i) items of Sj. That gives O(i²) per set and
**O(n³)** overall. For unambiguous grammars each item is added in only a
bounded number of ways, which gives **O(n²)** (thesis, section VIII).

Two implementation details from section VI of the thesis matter a lot in
practice, and `chart.cpp` has both:

- a hash table per set to check "is this item already here?" in O(1)
  (`EarleySet::lookup`), and
- per set, for every nonterminal B, the list of items waiting for B
  (`EarleySet::waiting`), so the completer does not scan the whole set.

## 5. The empty-rule bug and its fix

Rules like `A ::= ;` (empty) are a classic trap. Suppose `[A → •, i]` is
completed in Si. The completer looks into Si (since the origin is i itself)
for items waiting for A. But Si is still being built: an item
`[X → • A "b", i]` might be added *after* the completer ran, and then it never
moves past A. Earley's thesis notes the problem ("we must note this and check
for it") without spelling out a fix.

Aycock and Horspool's fix is one line of reasoning: if A is *nullable* (can
derive the empty string, which we compute beforehand with a fixed-point
iteration in `grammar.cpp`), then whenever the predictor predicts A, it may
also immediately move the dot over A. No completer is needed for that case.
See `Chart::predict`. Test `earley_empty_rules` exercises it.

## 6. Leo's optimisation: right recursion in linear time

Right recursion is natural in grammars (`List ::= Item List | Item`,
`Stmt ::= "if" E "then" Stmt`), but plain Earley handles it badly. Grammar RR
from the thesis, page 47, on input `x x x x`, **without** Leo
(`--dump-chart --no-leo`):

```
S4   (after "x")
    A → "x" •                             3
    A → "x" • A                           3
    A → "x" A •                           2     ┐
    ...                                         │ a chain of completions,
    A → "x" A •                           1     │ one item per earlier x
    A → "x" A •                           0     ┘
    <start> → A •                         0
```

Each set Si contains such a chain of length i, so the total work is
1 + 2 + … + n = **O(n²)**, even though the grammar is LR(1), which yacc parses in
linear time.

Joop Leo's observation: the chain is *deterministic*. When `A` is completed
with origin j and Sj contains **exactly one** item waiting for A, and A is
the **last** symbol of that item (`[A → "x" • A, j-1]`), then completing A
can only lead to that one item being completed, which can again only lead to
the next one, and so on. Where the chain ends (its *topmost* item) depends only
on (j, A), not on the current position i. So we compute it once, memoise it
in Sj (`EarleySet::leo`, `Chart::leo_item`), and from then on jump straight
to the top. With Leo (`--dump-chart`):

```
S4   (after "x")
    A → "x" •                             3
    A → "x" • A                           3
    <start> → A •                         0     ← reached in one step
    ...
```

`omni examples/thesis/rr.lang --stats` versus `--stats --no-leo` shows the
effect: 1,003 items versus 20,903 for 200 tokens. Leo proved that with this
optimisation Earley runs in linear time on every LR(k) grammar, without any
look-ahead.

**The catch.** The skipped chain items are needed later to build the parse
tree. After recognition, `Chart::expand_leo_links` walks from the accepting
item through all links that a parse tree could use, and re-creates the
skipped items on those paths only. Chains no tree passes through stay
skipped. Test `leo_gives_the_same_tree` checks that the trees are identical
with and without Leo.

## 7. From recognising to parsing

A recognizer says yes or no. A compiler needs the tree. Earley's thesis
(section XIV) suggests storing, for every item, *why* it was added. omni
does exactly that: every time an operation adds (or re-adds) an item, it
appends a **link**:

| link | created by | means: "this item = the predecessor item + ..." |
| --- | --- | --- |
| Scan | scanner | ... the token at position i |
| Complete | completer | ... the completed child item (a subtree) |
| Nullable | predictor (nullable fix) | ... an empty subtree |
| Leo | completer (Leo) | ... the end of a chain; expanded after recognition |

The *predecessor* is the same rule with the dot one place further left. So
following links from a completed item backwards yields the children of a
node from last to first. An item with **several links** can be derived in
several ways; that is where ambiguity lives. Items plus links form a compact
graph of *all* parse trees, even exponentially or infinitely many (grammars
UBDA and INF in `examples/thesis/`), in polynomial space.

`ParseTree::build` (`parse_tree.cpp`) turns that graph into one tree,
top-down from the accepting item, memoising the result per item. It reads
the links through a small interface, `ParseForest::derivations` ("in which
ways can this item be derived?"), so it works unchanged on the LRE
recognizer of section 8, which has no links:

```
children_of(item):                       # the subtrees left of the dot
    if item.dot == 0: return []
    for each link of item:
        prefix = children_of(link.predecessor)
        last   = the token / subtree / empty subtree the link adds
        if both exist and `last` passes the filters: candidate = prefix + [last]
    take the first candidate; if there were several, warn about ambiguity
```

Cycles (`R ::= R A` with a nullable A has infinitely many trees) are cut by
marking items "in progress" while they are being computed.

### Disambiguation filters

Expression grammars are easiest to write ambiguously:
`E ::= E "-" E | E "*" E | NUMBER`. For `1 - 2 * 3` both trees are in the
chart. The annotations `%left 1` on `-` and `%left 2` on `*` select one, using
the rule from SDF and yacc:

> A rule of precedence p may not have, at its leftmost or rightmost child, a
> subtree built by a rule of *lower* precedence. At *equal* precedence,
> `%left` forbids the rightmost child, `%right` forbids the leftmost child,
> and `%nonassoc` forbids both.

So `1 - 2 * 3` keeps `1 - (2 * 3)` (the `*`-subtree has higher precedence,
fine) and drops `(1 - 2) * 3` (a lower-precedence `-` under a `*`).
`1 - 2 - 3` keeps `(1 - 2) - 3` because the right child may not be another
`%left 1` rule. The check is local (parent rule, child position, child rule),
so it fits in the link loop above: see `priority_allows`.

Parentheses, `E ::= "(" E ")"`, carry no precedence, so anything may appear
inside them.

## 8. A faster Earley parser: LR(0) states (McLean & Horspool)

Plain Earley spends most of its time on the same groups of items, over and
over. In S0 above, predicting E always adds the same five items. In S2, the
predicted T brings the same three items. The paper *A Faster Earley Parser*
(Philippe McLean and R. Nigel Horspool, 1996) precomputes those groups. omni
implements it as the default recognizer (`earley/lr0.*`, `earley/lre.*`).
`--earley` switches back to the plain chart.

### LR(0) states

A **state** of the LR(0) automaton (the automaton behind yacc's tables) is a
set of dotted rules *without* origins:

- the **kernel**: the items that brought us here, all with the same symbol just
  left of the dot;
- the **closure**: everything the predictor would add: `[B → • γ]` for every B
  right of a dot, and, for a *nullable* B, also the item with the dot moved over
  B. That is the Aycock–Horspool fix of section 5, done once per state instead
  of once per item and position.

`goto(s, X)` is the state whose kernel is every item of `s` with X right of
the dot, the dot moved over X. It is the scanner (X a terminal) and the
completer (X a nonterminal) applied to a whole group of items at once.

Since omni reads grammars at run time, the automaton is built **lazily**: a
state and each of its `goto` edges are computed the first time the parser
needs them, then cached in the `Language`. Parsing `fib.tiny` touches 48
states, and a second parse touches no new ones.

### Sets of tuples

An LR(0) state alone forgets the origins. The paper's sets therefore hold
**tuples** ⟨state, one origin list per item⟩. The tuple stands for the Earley
items `[A → α • β, j]` for every item of the state and every j in its list.
Dot-0 items need no list: they were predicted right here, so their origin is
always the set's own position (the paper's section 6). `--dump-chart` on AE now
prints the same 30 Earley items as section 3, grouped by state:

```
E2   (after "+")
    state 5
        E → E "+" • T                         0
        T → • P                               2  (predicted)
        T → • T "*" P                         2  (predicted)
        P → • "a"                             2  (predicted)
E3   (after "a")
    state 1
        P → "a" •                             2
    state 2
        T → P •                               2
    state 6
        E → E "+" T •                         0
        T → T • "*" P                         2
    state 4
        E → E • "+" T                         0
        <start> → E •                         0
```

E2 is a single tuple with a single stored number.

### The algorithm

Earley's three operations become one, SHIFT:

```
SHIFT(E_j, X, i):  for every tuple ⟨s, origins⟩ in E_j with goto(s, X) defined:
                       put ⟨goto(s, X), origins moved along⟩ into E_i
                       (if E_i already has a tuple with that state, merge the lists)

E_0 = { ⟨initial state⟩ }
for i = 0 .. n-1:
    SHIFT(E_i, token i, i+1)                         the scanner
    while a complete item [A → γ •, j] in E_{i+1} got a new origin j:
        SHIFT(E_j, A, i+1)                           the completer
```

There is no predictor, because the states already contain the predictions.
For each item, the paper's table `DestItemPosition` says where its origin
list goes in the target state. omni stores it in `Transition::moves`.

### Leo, too

The paper does not combine its method with Leo's optimisation. omni does,
because otherwise LRE would be quadratic on right recursion. Leo's condition
("exactly one item of E_j waits for A, and A is its last symbol") is counted
over all tuples of E_j. The top of the chain is stored next to the tuples
(`Leo` lines in the dump), not in a tuple. A tuple of `goto(...)` would claim
that all the other items of that state are present too.

### Trees without links

LRE stores no links. Storing them would give back the memory it saves.
Instead `LreChart::derivations` searches. An item `[A → α X • β, j]` in E_i
came from `[A → α • X β, j]` in some E_k, plus a completed `[X → γ •, k]` in
E_i. The completed items of E_i give the candidates k, and a membership test
on E_k checks each one. This costs a little per item, but only for the items
on the tree. The tree builder does not know the difference: both recognizers
answer the same question through `ParseForest` (`earley/forest.hpp`).

### Results

On a 111,750-token `tiny` program (release build):

| | plain Earley | LRE |
| --- | --- | --- |
| recognition | 530–570 ms | 130 ms |
| stored | 2,158,515 items + 1,299,006 links | 219,001 tuples + 1,185,753 origins |
| largest set | 63 items | 4 tuples |

Both represent exactly the same 2,158,515 Earley items. The tests check that
for every example, and that all four combinations (Earley or LRE, with or
without Leo) give the same tree. The paper reports a speed-up of 10–15× in C
with hand-tuned tables. omni's is about 4×, because the tuples still use
general-purpose containers.

## 9. Where the time goes now

Recognition is no longer the slow part. For a generated Lua program of
220,000 tokens (release build), `--stats` reports roughly:

| stage | time |
| ----- | ---- |
| lexing (lazy DFA, `lexer/dfa.hpp`) | 22 ms |
| LRE recognition | 340 ms |
| building the tree | 550 ms |
| lowering and compilation | 110 ms |

Tree building used to take 2.2 s. Four changes brought it down, and each is
a standard technique worth knowing:

- **Cons lists.** A list node `L ::= L X` used to copy the children of its
  prefix, which is quadratic for long lists. Now children are linked cells
  `(head, tail)` that share their tails, as in Lisp, and are copied into a
  vector once, when the final node is made.
- **Open addressing.** The memo table (one entry per item) is a flat array
  with linear probing, not a `std::unordered_map` with one heap node per
  entry.
- **Reused buffers.** The candidate derivations of an item are collected in
  a buffer per recursion depth instead of a new vector per call.
- **An index of completed items.** LRE now sorts the completed items of a
  set by symbol once, so "who completed B here?" is a binary search.

`roadmap.md` lists what remains.
