// =============================================================================
// earley/lr0.hpp — the LR(0) automaton of a grammar, built lazily
// =============================================================================
//
// WHY. Look at any Earley set (docs/earley.md, section 3). Whenever the
// predictor adds [E → • T, i], it also adds [E → • E "+" T, i],
// [T → • P, i], [T → • T "*" P, i] and [P → • "a", i]: always the same
// group, always with the same origin i. Plain Earley rediscovers that group
// item by item, at every position where an E may start.
//
// The LR(0) automaton, the automaton behind yacc's tables, precomputes
// such groups. A *state* is a set of dotted rules (LR(0) items, written
// without an origin) that always occur together:
//
//   * the KERNEL: the items that brought us here, all with the same symbol
//     just left of the dot (or the start item [<start> → • S] in state 0);
//   * the CLOSURE: everything the predictor would add for them:
//       - [B → • γ]       for every B right of a dot (the predictor), and
//       - [A → α B • β]   for every nullable B right of a dot. This is the
//                         Aycock–Horspool nullable fix, done once, here.
//
// goto(state, X) is the state whose kernel is every item of `state` with X
// right of the dot, the dot moved over X. It is the scanner (X a terminal)
// and the completer (X a nonterminal) of Earley's algorithm, applied to a
// whole group of items at once.
//
// WHERE THE ORIGINS GO. LR(0) items have no origin, so a state alone is not
// an Earley set. lre.hpp pairs each state with one *origin list* per item
// (McLean & Horspool's BackPtrs). Not every item needs one:
//
//   * A dot-0 item [B → • γ] in set i always has origin i (it was predicted
//     right there). It needs no list. That is the paper's section 6:
//     non-kernel items are not stored.
//   * Every other item gets a SLOT: an index into the list of origin lists.
//
// Items inside one state share origins. [A → α B • β] added by the
// nullable rule has the same origins as [A → α • B β]. The state records
// this as "slot s FEEDS slot t". When [A → α • B β] is a predicted dot-0 item
// (origin = this set), the advanced item is SEEDED with the set's own
// position instead.
//
// LAZINESS. omni reads its grammar at run time, and the automaton of a
// programming-language grammar has hundreds or thousands of states, most of
// which a given program never visits. So states and goto edges are computed
// the first time the recognizer asks for them, and cached. One Lr0Automaton
// can serve any number of parses of the same grammar.
#pragma once

#include "grammar/grammar.hpp"

#include <cstdint>
#include <deque>
#include <map>
#include <unordered_map>
#include <vector>

namespace omni {

/// A dotted rule without an origin.
struct Lr0Item {
    RuleId rule;
    int dot;
};

/// goto(state, X), and how the origins move. For every item that has X
/// right of its dot, `moves` holds the pair (slot in the source state, slot
/// in the target state): the paper's DestItemPosition, in slot numbers.
/// A source slot of -1 means a dot-0 item, whose origin is the source set.
struct Transition {
    int target = -1;  // -1: no item has X right of the dot
    std::vector<std::pair<int, int>> moves;
};

struct Lr0State {
    std::vector<Lr0Item> items;  // kernel items first, then the closure
    int kernel_size = 0;

    // Per item position:
    std::vector<int> slot;         // origin-list index, or -1 for dot-0 items (origin = the set itself)
    std::vector<SymbolId> next;    // the symbol right of the dot, or -1 if the item is complete
    std::vector<int> complete;     // the positions of the complete items (for the tree builder)

    // Per slot:
    int slot_count = 0;
    std::vector<int> slot_item;                // the item position that owns the slot
    std::vector<std::vector<int>> slot_feeds;  // slots that receive every origin this slot receives
    std::vector<SymbolId> slot_completes;      // the rule's lhs if the item is complete, else -1
    std::vector<int> seeded_slots;             // slots that also get the set's own position as origin

    /// symbol -> positions of the items that have it right of the dot.
    std::unordered_map<SymbolId, std::vector<int>> waiting;
    /// (rule, dot) -> item position. Answers "is this item in the state?".
    std::unordered_map<std::uint64_t, int> position;

    /// The goto edges computed so far.
    std::unordered_map<SymbolId, Transition> transitions;

    int find(RuleId rule, int dot) const;
};

class Lr0Automaton {
public:
    explicit Lr0Automaton(const Grammar& grammar);

    const Grammar& grammar() const { return *grammar_; }

    /// The state whose kernel is [<start> → • Start].
    int initial_state() const { return 0; }
    const Lr0State& state(int id) const { return states_[static_cast<std::size_t>(id)]; }
    int state_count() const { return static_cast<int>(states_.size()); }

    /// goto(state, symbol), computed on first use.
    const Transition& transition(int state, SymbolId symbol);

private:
    /// Returns the state with this kernel, building it (with its closure) if
    /// it does not exist yet. `kernel` must be sorted.
    int state_for(const std::vector<Lr0Item>& kernel);

    const Grammar* grammar_;
    std::deque<Lr0State> states_;  // a deque never moves its elements, so references stay valid
    std::map<std::vector<std::uint64_t>, int> by_kernel_;
};

}  // namespace omni
