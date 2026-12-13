// =============================================================================
// earley/chart.hpp — Earley's recognizer
// =============================================================================
//
// This file is the core of the project. Read docs/earley.md for the long
// version with a worked example; here is the short one.
//
// ITEMS. An Earley item is a rule with a dot plus an origin:
//
//         [ Expr → Expr "+" • Term ,  2 ]
//
// It says: "we are trying to recognise `Expr "+" Term`, which started right
// before token 2, and everything left of the dot has already been seen".
// (Earley calls this a *state*; the thesis also attaches a look-ahead string
// to it. We use no look-ahead, i.e. k = 0, as most modern Earley parsers do.)
//
// SETS. For an input of n tokens we build n+1 sets S0 ... Sn. Set Si holds
// every item that is consistent with the first i tokens. We fill them from
// left to right; while processing Si, three operations add items:
//
//   PREDICTOR  item [A → α • B β, j] in Si, B a nonterminal:
//              we now expect a B starting at i, so add [B → • γ, i] for
//              every rule B → γ.
//   SCANNER    item [A → α • t β, j] in Si, t a terminal, and token i is a t:
//              add [A → α t • β, j] to S(i+1).
//   COMPLETER  item [B → γ •, j] in Si (the dot is at the end):
//              a B spans tokens j..i. Every item in Sj that waited for a B,
//              [A → α • B β, k], can move its dot: add [A → α B • β, k] to Si.
//
// The input is accepted if Sn contains [<start> → Start •, 0].
//
// Two classic refinements are implemented:
//
//   * NULLABLE FIX (Aycock & Horspool, "Practical Earley Parsing", 2002).
//     Completing an empty rule [B → •, i] in Si must advance items in Si
//     itself, but some of them may only be added *later* while Si is still
//     being processed, and would be missed. Earley's thesis mentions this
//     and notes that "we must note this and check for it". The simple fix:
//     the predictor, when it predicts a nullable B, also immediately adds
//     the item with the dot moved over B.
//
//   * LEO'S OPTIMISATION (Joop Leo, 1991). Right recursion like
//     A → x A | x makes plain Earley quadratic: after n x's the completer
//     walks up a chain of n items at the end (see grammar RR on page 47 of
//     the thesis). Leo noticed that such chains are *deterministic*: when
//     the set Sj contains exactly one item waiting for B, and B is its last
//     symbol, completing B will just complete that item, which completes the
//     next one, and so on. So we memoise, per (set, symbol), where the chain
//     ends (the "topmost" item) and jump there in one step. This makes Earley
//     linear on all LR(k) grammars (without look-ahead!).
//
// LINKS. A recognizer only answers yes or no. To build a parse tree later,
// each item remembers *why* it exists: a list of links. A link says "this
// item is the item `predecessor` (same rule, dot one step to the left) with
// one more child, namely ...":
//
//     Scan:      ... the token at `token`
//     Complete:  ... the completed item `cause` (a subtree)
//     Nullable:  ... an empty derivation of `symbol` (from the nullable fix)
//     Leo:       ... the end of a Leo chain; expanded after recognition,
//                    see expand_leo_links
//
// An item reached in several ways keeps several links: that is exactly how
// ambiguity shows up. Together the items and links form a compact
// representation of *all* parse trees, from which earley/parse_tree.cpp
// picks one (Earley's thesis, section XIV, describes the same idea).
#pragma once

#include "earley/forest.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace omni {

/// Names an item: which set it lives in and its index inside that set.
/// We use indices, not pointers, because sets grow (vectors reallocate).
struct ItemRef {
    int set = -1;
    int index = -1;
    bool valid() const { return set >= 0; }
};

enum class LinkKind { Scan, Complete, Nullable, Leo };

struct Link {
    LinkKind kind = LinkKind::Scan;
    ItemRef predecessor;    // same rule, dot one position to the left
    ItemRef cause;          // Complete, Leo: the completed child item
    int token = -1;         // Scan: index of the scanned token
    SymbolId symbol = -1;   // Nullable: the skipped symbol. Leo: the completed symbol
    int leo_set = -1;       // Leo: the set in which the chain starts
    // Set by expand_leo_links when an expanded Leo link turns out to be
    // identical to another link of the same item. Such a link describes the
    // same derivation twice and must be ignored, or the tree builder would
    // report an ambiguity that does not exist.
    bool redundant = false;
};

struct Item {
    RuleId rule;
    int dot;     // number of right-hand-side symbols already recognised
    int origin;  // index of the set in which recognising this rule started
    std::vector<Link> links;
};

/// The memoised result of Leo's chain search for (set j, symbol B).
struct LeoItem {
    RuleId top_rule;     // the topmost item of the chain: [top_rule → ... •, top_origin]
    int top_origin;
    ItemRef predecessor; // the unique item in set j that waits for B
};

struct EarleySet {
    std::vector<Item> items;
    // (rule, dot, origin) -> index in `items`: adding an item twice must not
    // create a duplicate, it only adds a link.
    std::unordered_map<std::uint64_t, int> lookup;
    // nonterminal B -> items in this set whose dot is in front of B.
    // This is what the completer needs; Earley's thesis calls it
    // implementation note (4).
    std::unordered_map<SymbolId, std::vector<int>> waiting;
    // Leo memo: symbol -> chain result (nullopt = no deterministic chain).
    std::unordered_map<SymbolId, std::optional<LeoItem>> leo;
};

struct ChartStats {
    std::size_t items = 0;
    std::size_t links = 0;
    std::size_t largest_set = 0;
};

/// The Earley chart. As a ParseForest it answers the tree builder's
/// questions by reading links (see forest.hpp).
class Chart : public ParseForest {
public:
    /// Runs the recognizer. Throws a syntax `Error` that names the
    /// unexpected token and lists the expected ones. `end_of_input` is the
    /// location used for "unexpected end of input".
    static Chart parse(const Grammar& grammar, const std::vector<Token>& tokens, SourceLoc end_of_input,
                       const ParseOptions& options = {});

    const Grammar& grammar() const override { return *grammar_; }
    const std::vector<Token>& tokens() const override { return *tokens_; }
    SourceLoc end_of_input() const override { return end_of_input_; }

    int set_count() const { return static_cast<int>(sets_.size()); }
    const EarleySet& set(int index) const { return sets_[static_cast<std::size_t>(index)]; }
    const Item& item(ItemRef ref) const;

    /// The item [<start> → Start •, 0] in the last set.
    ItemRef accepting_item() const;

    /// Replaces every Leo link that is reachable from the accepting item by
    /// ordinary Complete links, re-creating the chain items the recognizer
    /// skipped. Must run before the parse tree is built, which then never sees
    /// a Leo link. Unreachable chains are left alone, so the memory savings
    /// of Leo's optimisation are kept where they matter.
    void expand_leo_links();

    // -- ParseForest -----------------------------------------------------------
    ItemKey root_item() const override;
    void derivations(const ItemKey& item, std::vector<Derivation>& out) const override;
    void prepare_for_trees() override { expand_leo_links(); }
    /// All sets in the notation of Earley's thesis (for --dump-chart).
    std::string dump() const override;
    std::string summary() const override;

    ChartStats stats() const;

private:
    Chart(const Grammar& grammar, const std::vector<Token>& tokens, SourceLoc end_of_input);

    void recognize(const ParseOptions& options);
    void predict(ItemRef item, SymbolId symbol);
    void scan(ItemRef item, SymbolId terminal);
    void complete(ItemRef item, const ParseOptions& options);
    std::optional<LeoItem> leo_item(int set, SymbolId symbol);
    Link expand_leo(ItemRef top, const Link& leo, std::vector<ItemRef>& touched);

    /// Adds [rule, dot, origin] to a set unless present; appends `link` (if
    /// any) to the item either way. Returns the item and whether it is new.
    std::pair<ItemRef, bool> add_item(int set, RuleId rule, int dot, int origin, const Link* link);

    static bool has_link(const Item& item, const Link& link);
    Error syntax_error(int position) const;

    const Grammar* grammar_;
    const std::vector<Token>* tokens_;
    SourceLoc end_of_input_;
    std::vector<EarleySet> sets_;
};

}  // namespace omni
