// =============================================================================
// earley/lre.hpp — "A Faster Earley Parser" (McLean & Horspool, 1996)
// =============================================================================
//
// Read chart.hpp and lr0.hpp first. This recognizer computes exactly the same
// Earley sets as Chart, but stores them differently.
//
// THE REPRESENTATION. An LRE set E_i is a list of TUPLES
//
//         < LR(0) state s,  one origin list per slot of s >
//
// and stands for the Earley items
//
//     [A → α • β, j]   for every item A → α • β of s and every origin j in
//                      its list (or j = i for dot-0 items, which have none).
//
// The paper calls the origin lists BackPtrs. The AE example from
// docs/earley.md, set S2 (after "a +"), is a single tuple:
//
//     state { E → E "+" • T,  T → • P,  T → • T "*" P,  P → • "a" }
//     origins:  E → E "+" • T: [0]       (the other three: dot 0, origin 2)
//
// Four items, one stored number. Without this trick, every one of those items
// would be created, hashed and stored at every position where a T can start.
//
// THE OPERATIONS. Earley's three operations become two:
//
//   SHIFT(E_j, X, i)   for every tuple <s, origins> in E_j with goto(s, X)
//                      defined: put a tuple <goto(s, X), ...> into E_i and
//                      move the origin lists along (Transition::moves).
//                      This is the scanner when X is token i-1, and the
//                      completer when X is a nonterminal completed in E_i
//                      with origin j.
//   (prediction)       happens inside goto: the target state already
//                      contains the closure.
//
// The main loop (the paper's RECOGNIZER):
//
//     E_0 = { <initial state, -> }
//     for i = 0 .. n-1:
//         E_{i+1} = SHIFT(E_i, token i, i+1)
//         while some complete item [A → γ •, j] in E_{i+1} is new, j < i+1:
//             SHIFT(E_j, A, i+1)  and merge into E_{i+1}
//
// "Merge" means: if E_i already has a tuple with the same state, the new
// origins are added to its lists (the paper's MERGE1). Every new origin of a
// complete item is a new completion, so it goes on a work list. A
// completion with origin j = i is an empty derivation, already handled by
// the nullable skip inside the states. SHIFT(E_j, A) gives the same result
// however often it is called, so each pair (j, A) is shifted at most once per
// set (`done_`).
//
// LEO. The paper does not combine its method with Leo's optimisation, but
// the two fit together. Leo's condition, "exactly one item in E_j waits for
// A, and A is its last symbol", is counted over all tuples of E_j. When it
// holds, the completion jumps to the top of the chain, and the top item is
// recorded in E_i as a LeoCompletion. It lives outside the tuples: a tuple
// of goto(...) would claim that all its other items are present too.
//
// PARSE TREES. No links are stored. derivations() finds them by searching:
// [A → α X • β, j] in E_i came from [A → α • X β, j] in some E_k plus a
// completed [X → γ •, k] in E_i. Candidates k come from the completed items
// of E_i, and `contains` checks the predecessor. This work is done only for
// the items on the tree, not for every item of every set. The middle of a
// Leo chain is re-created when the tree builder first asks about its top;
// its derivations are known from the chain walk and are stored explicitly.
#pragma once

#include "earley/forest.hpp"
#include "earley/lr0.hpp"

#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace omni {

struct LreTuple {
    int state;
    std::vector<std::vector<int>> origins;  // one list per slot of the state
};

/// A complete item that Leo's shortcut added: [top_rule → ... •, top_origin].
/// It was caused by completing `symbol` with origin `leo_set`. That is where
/// the chain starts, and the place to look when the chain is re-created.
struct LeoCompletion {
    RuleId top_rule;
    int top_origin;
    SymbolId symbol;
    int leo_set;
};

/// The memoised result of Leo's chain search for (set j, symbol B).
struct LreLeoItem {
    RuleId top_rule;
    int top_origin;
    ItemKey predecessor;  // the unique item [A → α • B, k] in set j
};

struct LreSet {
    std::vector<LreTuple> tuples;
    std::vector<LeoCompletion> leo_completions;
    std::unordered_map<SymbolId, std::optional<LreLeoItem>> leo;  // Leo memo
};

struct LreStats {
    std::size_t tuples = 0;
    std::size_t origins = 0;       // stored origin numbers (the paper's back pointers)
    std::size_t items = 0;         // Earley items represented: what Chart would store
    std::size_t largest_set = 0;   // in tuples
    int states = 0;                // LR(0) states built so far
};

class LreChart : public ParseForest {
public:
    /// Runs the recognizer. `automaton` may be shared between parses of the
    /// same grammar (it caches the states it builds); if null, a fresh one
    /// is made. Throws the same syntax errors as Chart::parse.
    static LreChart parse(const Grammar& grammar, const std::vector<Token>& tokens, SourceLoc end_of_input,
                          const ParseOptions& options = {}, std::shared_ptr<Lr0Automaton> automaton = nullptr);

    const Grammar& grammar() const override { return *grammar_; }
    const std::vector<Token>& tokens() const override { return *tokens_; }
    SourceLoc end_of_input() const override { return end_of_input_; }

    int set_count() const { return static_cast<int>(sets_.size()); }
    const LreSet& set(int index) const { return sets_[static_cast<std::size_t>(index)]; }
    const Lr0Automaton& automaton() const { return *automaton_; }

    /// Is the Earley item [rule, dot, origin] in set `set`?
    bool contains(int set, RuleId rule, int dot, int origin) const;

    // -- ParseForest -----------------------------------------------------------
    ItemKey root_item() const override;
    void derivations(const ItemKey& item, std::vector<Derivation>& out) const override;
    std::string dump() const override;
    std::string summary() const override;

    LreStats stats() const;

private:
    LreChart(const Grammar& grammar, const std::vector<Token>& tokens, SourceLoc end_of_input,
             std::shared_ptr<Lr0Automaton> automaton);

    void recognize(const ParseOptions& options);
    void process_completions(int i, const ParseOptions& options);
    void complete(int i, SymbolId symbol, int origin, const ParseOptions& options);
    void shift(int from, SymbolId symbol, int to);
    int tuple_for(int set, int state);
    void add_origin(int set, int tuple, int slot, int origin);
    std::optional<LreLeoItem> leo_item(int set, SymbolId symbol);
    Error syntax_error(int position) const;

    const Grammar* grammar_;
    const std::vector<Token>* tokens_;
    SourceLoc end_of_input_;
    std::shared_ptr<Lr0Automaton> automaton_;
    std::vector<LreSet> sets_;

    // Work list of the set being built: completions (symbol, origin) to process.
    std::vector<std::pair<SymbolId, int>> pending_;
    std::unordered_set<std::uint64_t> done_;  // (origin, symbol) pairs already shifted into this set

    // -- for derivations(): built lazily, hence `mutable` ---------------------
    // Per set: the completed items [rule → ... •, origin], sorted by the
    // rule's left-hand symbol. A set holds only a handful, so a sorted
    // vector (binary search) beats a hash table, and costs one allocation.
    struct Completed {
        SymbolId symbol;
        RuleId rule;
        int origin;
    };
    struct CompletedIndex {
        bool built = false;
        std::vector<Completed> items;
        std::vector<bool> leo_expanded;  // per LeoCompletion of the set
        /// The completed items whose left-hand side is `symbol`.
        std::pair<const Completed*, const Completed*> with_symbol(SymbolId symbol) const;
    };
    CompletedIndex& completed_index(int set) const;
    void expand_leo_chains(int set, RuleId rule, int origin) const;
    mutable std::vector<CompletedIndex> completed_;  // indexed by set
    // Derivations of the items of expanded Leo chains (the chain items are
    // not in any tuple, so derivations() could not find them by searching).
    mutable std::unordered_map<ItemKey, std::vector<Derivation>, ItemKeyHash> leo_derivations_;
};

}  // namespace omni
