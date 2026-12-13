#include "lexer/dfa.hpp"

namespace omni {

LazyDfa::LazyDfa(Nfa nfa) : nfa_(std::move(nfa)) { state_for(nfa_.epsilon_closure({0})); }

/// The DFA state for a set of NFA states, created on first use.
int LazyDfa::state_for(std::vector<int> nfa_states) const
{
    if (auto found = ids_.find(nfa_states); found != ids_.end()) return found->second;
    State state;
    state.next.fill(kUnknown);
    for (int s : nfa_states) {
        int accept = nfa_.state(s).accept;
        if (accept >= 0 && (state.accept < 0 || accept < state.accept)) state.accept = accept;
    }
    state.nfa_states = nfa_states;
    const int id = static_cast<int>(states_.size());
    states_.push_back(std::move(state));
    ids_.emplace(std::move(nfa_states), id);
    return id;
}

/// next[state][byte], computing it the first time it is asked for.
int LazyDfa::step(int state, unsigned char byte) const
{
    int target = states_[static_cast<std::size_t>(state)].next[byte];
    if (target != kUnknown) return target;
    std::vector<int> moved;
    for (int s : states_[static_cast<std::size_t>(state)].nfa_states) {
        const Nfa::State& nfa_state = nfa_.state(s);
        if (nfa_state.has_byte_edge && nfa_state.bytes.test(byte)) moved.push_back(nfa_state.byte_target);
    }
    target = moved.empty() ? kDead : state_for(nfa_.epsilon_closure(moved));
    states_[static_cast<std::size_t>(state)].next[byte] = target;  // after state_for: it may grow states_
    return target;
}

std::optional<Nfa::Match> LazyDfa::longest_match(std::string_view input, std::size_t position) const
{
    std::optional<Nfa::Match> best;
    int state = 0;  // the start state
    for (std::size_t i = position; i < input.size(); ++i) {
        state = step(state, static_cast<unsigned char>(input[i]));
        if (state == kDead) break;
        // Maximal munch: remember the latest accepting position, keep going.
        const int accept = states_[static_cast<std::size_t>(state)].accept;
        if (accept >= 0) best = Nfa::Match{i - position + 1, accept};
    }
    return best;
}

}  // namespace omni
