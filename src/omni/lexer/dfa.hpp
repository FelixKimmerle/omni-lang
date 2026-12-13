// =============================================================================
// lexer/dfa.hpp — a deterministic automaton, built lazily from the NFA
// =============================================================================
//
// Simulating the NFA (lexer/regex.hpp) costs, for every byte of the input,
// a walk over the whole set of current NFA states plus their ε-closures.
// For a lexer that sees every byte of every program, that adds up.
//
// THE SUBSET CONSTRUCTION (Rabin and Scott, 1959; the dragon book, §3.7)
// removes that cost. Its idea: the set of NFA states the simulation is in
// after reading some input depends only on the input, so make each such
// SET one state of a new, deterministic automaton (DFA):
//
//     DFA start state      = ε-closure({NFA start state})
//     DFA edge S --b--> T  : T = ε-closure(all NFA states one b-edge away from S)
//     S accepts token k    : S contains an accepting NFA state for k
//                            (the smallest k if there are several: priority)
//
// After that, reading a byte is a single table lookup: next[S][b].
//
// LAZINESS. In theory the DFA can have exponentially many states (2^n sets
// of n NFA states). In practice a lexer reaches a few hundred. So, like the
// LR(0) automaton of the parser (earley/lr0.hpp), we build a DFA state only
// when the input first leads to it, and its edges one byte at a time. A
// table entry is "not computed yet" until then. Typical programs touch only
// a fraction of the theoretical automaton, and the first few lines of input
// build almost everything the rest needs.
//
// Results are cached across calls, so the automaton is `mutable` state of an
// otherwise const object (not thread-safe, like the parser's automaton).
#pragma once

#include "lexer/regex.hpp"

#include <array>
#include <map>
#include <optional>
#include <string_view>
#include <vector>

namespace omni {

class LazyDfa {
public:
    LazyDfa() = default;
    explicit LazyDfa(Nfa nfa);

    /// The same answer as Nfa::longest_match, computed with the DFA.
    std::optional<Nfa::Match> longest_match(std::string_view input, std::size_t position) const;

    /// How many DFA states have been built so far (for tests and statistics).
    std::size_t state_count() const { return states_.size(); }

private:
    static constexpr int kUnknown = -2;  // the edge has not been computed yet
    static constexpr int kDead = -1;     // no NFA state survives: no token continues here

    struct State {
        std::vector<int> nfa_states;  // sorted: the set this DFA state stands for
        int accept = -1;              // the winning accept id, or -1
        std::array<int, 256> next;    // per byte: the next DFA state, kDead or kUnknown
    };

    int state_for(std::vector<int> nfa_states) const;
    int step(int state, unsigned char byte) const;

    Nfa nfa_;
    mutable std::vector<State> states_;
    mutable std::map<std::vector<int>, int> ids_;  // NFA state set -> DFA state
};

}  // namespace omni
