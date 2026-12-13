#include "earley/lr0.hpp"

#include <algorithm>

namespace omni {

namespace {
std::uint64_t pack(RuleId rule, int dot)
{
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(rule)) << 32) | static_cast<std::uint32_t>(dot);
}
}  // namespace

int Lr0State::find(RuleId rule, int dot) const
{
    auto found = position.find(pack(rule, dot));
    return found == position.end() ? -1 : found->second;
}

Lr0Automaton::Lr0Automaton(const Grammar& grammar) : grammar_(&grammar)
{
    state_for({Lr0Item{grammar.start_rule(), 0}});  // becomes state 0
}

int Lr0Automaton::state_for(const std::vector<Lr0Item>& kernel)
{
    std::vector<std::uint64_t> key;
    for (const Lr0Item& item : kernel) key.push_back(pack(item.rule, item.dot));
    if (auto found = by_kernel_.find(key); found != by_kernel_.end()) return found->second;

    const int id = static_cast<int>(states_.size());
    by_kernel_.emplace(std::move(key), id);
    Lr0State& state = states_.emplace_back();
    state.kernel_size = static_cast<int>(kernel.size());

    // Adds an item unless present; returns its position either way.
    auto add = [&](RuleId rule, int dot) {
        auto [it, inserted] = state.position.try_emplace(pack(rule, dot), static_cast<int>(state.items.size()));
        if (inserted) state.items.push_back(Lr0Item{rule, dot});
        return it->second;
    };
    for (const Lr0Item& item : kernel) add(item.rule, item.dot);

    // The closure: a work list over the growing item vector, exactly like
    // the processing of an Earley set, but without origins. We remember the
    // nullable-skip edges (from -> to) to compute the feeds below.
    std::vector<std::pair<int, int>> skips;
    for (std::size_t p = 0; p < state.items.size(); ++p) {
        const Lr0Item item = state.items[p];  // copy: add() may reallocate
        const Rule& rule = grammar_->rule(item.rule);
        if (item.dot == static_cast<int>(rule.rhs.size())) continue;
        SymbolId next = rule.rhs[static_cast<std::size_t>(item.dot)];
        if (grammar_->is_terminal(next)) continue;
        for (RuleId alternative : grammar_->symbol(next).rules) add(alternative, 0);  // predictor
        if (grammar_->symbol(next).nullable) {                                      // nullable fix
            skips.emplace_back(static_cast<int>(p), add(item.rule, item.dot + 1));
        }
    }

    // Per item: slot and next symbol.
    const std::size_t count = state.items.size();
    state.slot.assign(count, -1);
    state.next.assign(count, -1);
    for (std::size_t p = 0; p < count; ++p) {
        const Lr0Item& item = state.items[p];
        const Rule& rule = grammar_->rule(item.rule);
        const bool complete = item.dot == static_cast<int>(rule.rhs.size());
        if (!complete) {
            state.next[p] = rule.rhs[static_cast<std::size_t>(item.dot)];
            state.waiting[state.next[p]].push_back(static_cast<int>(p));
        } else {
            state.complete.push_back(static_cast<int>(p));
        }
        if (item.dot == 0) continue;  // origin is always the set itself: no slot needed
        state.slot[p] = state.slot_count++;
        state.slot_item.push_back(static_cast<int>(p));
        state.slot_completes.push_back(complete ? rule.lhs : -1);
    }
    state.slot_feeds.resize(static_cast<std::size_t>(state.slot_count));

    // Per slot: where its origins flow. The target of a skip has dot >= 1,
    // so it always has a slot.
    for (auto [from, to] : skips) {
        const int target = state.slot[static_cast<std::size_t>(to)];
        const int source = state.slot[static_cast<std::size_t>(from)];
        std::vector<int>& list = source < 0 ? state.seeded_slots : state.slot_feeds[static_cast<std::size_t>(source)];
        if (std::find(list.begin(), list.end(), target) == list.end()) list.push_back(target);
    }
    return id;
}

const Transition& Lr0Automaton::transition(int state_id, SymbolId symbol)
{
    {
        const Lr0State& state = states_[static_cast<std::size_t>(state_id)];
        if (auto found = state.transitions.find(symbol); found != state.transitions.end()) return found->second;
    }

    Transition transition;
    std::vector<Lr0Item> kernel;
    {
        const Lr0State& state = states_[static_cast<std::size_t>(state_id)];
        if (auto waiting = state.waiting.find(symbol); waiting != state.waiting.end()) {
            for (int p : waiting->second) {
                const Lr0Item& item = state.items[static_cast<std::size_t>(p)];
                kernel.push_back(Lr0Item{item.rule, item.dot + 1});
            }
        }
    }
    if (!kernel.empty()) {
        // A canonical (sorted) kernel, so that equal kernels find the same state.
        std::sort(kernel.begin(), kernel.end(), [](const Lr0Item& a, const Lr0Item& b) {
            return pack(a.rule, a.dot) < pack(b.rule, b.dot);
        });
        transition.target = state_for(kernel);  // may add states: re-fetch references afterwards
        const Lr0State& source = states_[static_cast<std::size_t>(state_id)];
        const Lr0State& target = states_[static_cast<std::size_t>(transition.target)];
        for (int p : source.waiting.at(symbol)) {
            const Lr0Item& item = source.items[static_cast<std::size_t>(p)];
            const int to = target.find(item.rule, item.dot + 1);
            transition.moves.emplace_back(source.slot[static_cast<std::size_t>(p)],
                                          target.slot[static_cast<std::size_t>(to)]);
        }
    }
    Lr0State& state = states_[static_cast<std::size_t>(state_id)];
    return state.transitions.emplace(symbol, std::move(transition)).first->second;
}

}  // namespace omni
