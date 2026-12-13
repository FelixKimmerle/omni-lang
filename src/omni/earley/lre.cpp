#include "earley/lre.hpp"

#include <algorithm>
#include <set>

namespace omni {

namespace {
std::uint64_t pair_key(int a, int b)
{
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(a)) << 32) | static_cast<std::uint32_t>(b);
}

bool has(const std::vector<int>& list, int value) { return std::find(list.begin(), list.end(), value) != list.end(); }
}  // namespace

LreChart::LreChart(const Grammar& grammar, const std::vector<Token>& tokens, SourceLoc end_of_input,
                   std::shared_ptr<Lr0Automaton> automaton)
    : grammar_(&grammar), tokens_(&tokens), end_of_input_(end_of_input), automaton_(std::move(automaton)),
      sets_(tokens.size() + 1)
{
    if (!automaton_) automaton_ = std::make_shared<Lr0Automaton>(grammar);
}

LreChart LreChart::parse(const Grammar& grammar, const std::vector<Token>& tokens, SourceLoc end_of_input,
                         const ParseOptions& options, std::shared_ptr<Lr0Automaton> automaton)
{
    LreChart chart(grammar, tokens, end_of_input, std::move(automaton));
    chart.recognize(options);
    return chart;
}

// ---------------------------------------------------------------------------
// The main loop (the paper's RECOGNIZER)
// ---------------------------------------------------------------------------

void LreChart::recognize(const ParseOptions& options)
{
    const int n = static_cast<int>(tokens_->size());
    // E0 = { <initial state> }. Its only kernel item [<start> → • Start] has
    // dot 0, so its origin (0) is implicit, like every prediction.
    tuple_for(0, automaton_->initial_state());

    for (int i = 0; i < n; ++i) {
        shift(i, (*tokens_)[static_cast<std::size_t>(i)].kind, i + 1);  // the scanner
        if (sets_[static_cast<std::size_t>(i) + 1].tuples.empty()) throw syntax_error(i);
        process_completions(i + 1, options);  // the completer, until nothing changes
    }
    if (!root_item().valid()) throw syntax_error(n);
}

/// Works through the completions queued for set i. New ones are queued by
/// add_origin while we go, so this is the paper's "repeat until no change".
void LreChart::process_completions(int i, const ParseOptions& options)
{
    done_.clear();
    while (!pending_.empty()) {
        auto [symbol, origin] = pending_.back();
        pending_.pop_back();
        if (!done_.insert(pair_key(origin, symbol)).second) continue;
        complete(i, symbol, origin, options);
    }
}

/// `symbol` was completed in set i with origin j < i.
void LreChart::complete(int i, SymbolId symbol, int j, const ParseOptions& options)
{
    if (options.use_leo) {
        std::optional<LreLeoItem> leo = leo_item(j, symbol);
        // A chain of length one (the top is the waiting item itself) gains
        // nothing: the ordinary shift below moves exactly that item.
        if (leo && (leo->top_rule != leo->predecessor.rule || leo->top_origin != leo->predecessor.origin)) {
            LreSet& set = sets_[static_cast<std::size_t>(i)];
            set.leo_completions.push_back(LeoCompletion{leo->top_rule, leo->top_origin, symbol, j});
            pending_.emplace_back(grammar_->rule(leo->top_rule).lhs, leo->top_origin);  // the top completes, too
            return;
        }
    }
    shift(j, symbol, i);
}

/// SHIFT(E_from, symbol, to): moves the dot over `symbol` in every item of
/// E_from that expects it, and puts the results into E_to.
void LreChart::shift(int from, SymbolId symbol, int to)
{
    const std::size_t tuple_count = sets_[static_cast<std::size_t>(from)].tuples.size();
    for (std::size_t t = 0; t < tuple_count; ++t) {
        const int state = sets_[static_cast<std::size_t>(from)].tuples[t].state;
        const Transition& transition = automaton_->transition(state, symbol);
        if (transition.target < 0) continue;

        const int dest = tuple_for(to, transition.target);
        for (auto [from_slot, to_slot] : transition.moves) {
            if (from_slot < 0) {
                add_origin(to, dest, to_slot, from);  // a predicted item: its origin is `from` itself
                continue;
            }
            // from != to, so this list does not change while we read it.
            for (int origin : sets_[static_cast<std::size_t>(from)].tuples[t].origins[static_cast<std::size_t>(from_slot)]) {
                add_origin(to, dest, to_slot, origin);
            }
        }
    }
}

/// The tuple of set `set` for `state`, created if it does not exist yet (the
/// paper's MERGE: one tuple per state and set).
int LreChart::tuple_for(int set_index, int state_id)
{
    std::vector<LreTuple>& tuples = sets_[static_cast<std::size_t>(set_index)].tuples;
    // Sets hold few tuples (one per LR(0) state that is active here), so a
    // linear search is fine.
    for (std::size_t t = 0; t < tuples.size(); ++t) {
        if (tuples[t].state == state_id) return static_cast<int>(t);
    }
    const Lr0State& state = automaton_->state(state_id);
    tuples.push_back(LreTuple{state_id, std::vector<std::vector<int>>(static_cast<std::size_t>(state.slot_count))});
    const int index = static_cast<int>(tuples.size()) - 1;
    // Items that skipped a nullable symbol right after a prediction start
    // here, so their origin is this set.
    for (int slot : state.seeded_slots) add_origin(set_index, index, slot, set_index);
    return index;
}

/// Adds `origin` to a slot's list unless present, and passes it on to the
/// slots this one feeds (nullable skips). A new origin of a complete item
/// is a new completion, so it is queued.
void LreChart::add_origin(int set_index, int tuple, int slot, int origin)
{
    LreTuple& t = sets_[static_cast<std::size_t>(set_index)].tuples[static_cast<std::size_t>(tuple)];
    std::vector<int>& list = t.origins[static_cast<std::size_t>(slot)];
    if (has(list, origin)) return;
    list.push_back(origin);

    const Lr0State& state = automaton_->state(t.state);
    const SymbolId completes = state.slot_completes[static_cast<std::size_t>(slot)];
    // origin == set: an empty derivation, already covered by the nullable skips.
    if (completes >= 0 && origin != set_index) pending_.emplace_back(completes, origin);
    for (int fed : state.slot_feeds[static_cast<std::size_t>(slot)]) add_origin(set_index, tuple, fed, origin);
}

// ---------------------------------------------------------------------------
// Leo's optimisation (compare Chart::leo_item)
// ---------------------------------------------------------------------------

std::optional<LreLeoItem> LreChart::leo_item(int j, SymbolId symbol)
{
    {
        LreSet& set = sets_[static_cast<std::size_t>(j)];
        if (auto memo = set.leo.find(symbol); memo != set.leo.end()) return memo->second;
        set.leo[symbol] = std::nullopt;  // "in progress": cuts cycles in cyclic grammars
    }

    // Count the Earley items of E_j that wait for `symbol`, over all tuples.
    int count = 0;
    ItemKey only;
    for (const LreTuple& tuple : sets_[static_cast<std::size_t>(j)].tuples) {
        const Lr0State& state = automaton_->state(tuple.state);
        auto waiting = state.waiting.find(symbol);
        if (waiting == state.waiting.end()) continue;
        for (int p : waiting->second) {
            const Lr0Item& item = state.items[static_cast<std::size_t>(p)];
            const int slot = state.slot[static_cast<std::size_t>(p)];
            if (slot < 0) {
                ++count;
                only = ItemKey{j, item.rule, item.dot, j};
            } else {
                const std::vector<int>& origins = tuple.origins[static_cast<std::size_t>(slot)];
                count += static_cast<int>(origins.size());
                if (!origins.empty()) only = ItemKey{j, item.rule, item.dot, origins.front()};
            }
        }
        if (count > 1) break;
    }

    std::optional<LreLeoItem> result;
    if (count == 1) {
        const Rule& rule = grammar_->rule(only.rule);
        if (only.dot + 1 == static_cast<int>(rule.rhs.size())) {  // `symbol` is the last one
            std::optional<LreLeoItem> above = leo_item(only.origin, rule.lhs);
            result = above ? LreLeoItem{above->top_rule, above->top_origin, only}
                           : LreLeoItem{only.rule, only.origin, only};
        }
    }
    sets_[static_cast<std::size_t>(j)].leo[symbol] = result;
    return result;
}

// ---------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------

bool LreChart::contains(int set_index, RuleId rule, int dot, int origin) const
{
    const LreSet& set = sets_[static_cast<std::size_t>(set_index)];
    if (dot == 0 && origin != set_index) return false;  // predictions always start here
    for (const LreTuple& tuple : set.tuples) {
        const Lr0State& state = automaton_->state(tuple.state);
        const int p = state.find(rule, dot);
        if (p < 0) continue;
        const int slot = state.slot[static_cast<std::size_t>(p)];
        if (slot < 0 || has(tuple.origins[static_cast<std::size_t>(slot)], origin)) return true;
    }
    if (dot == static_cast<int>(grammar_->rule(rule).rhs.size())) {
        for (const LeoCompletion& leo : set.leo_completions) {
            if (leo.top_rule == rule && leo.top_origin == origin) return true;
        }
    }
    return false;
}

ItemKey LreChart::root_item() const
{
    const int last = static_cast<int>(sets_.size()) - 1;
    if (!contains(last, grammar_->start_rule(), 1, 0)) return {};
    return ItemKey{last, grammar_->start_rule(), 1, 0};
}

Error LreChart::syntax_error(int position) const
{
    std::set<std::string> expected;
    for (const LreTuple& tuple : sets_[static_cast<std::size_t>(position)].tuples) {
        for (SymbolId next : automaton_->state(tuple.state).next) {
            if (next >= 0 && grammar_->is_terminal(next)) expected.insert(grammar_->symbol(next).name);
        }
    }
    return omni::syntax_error(*grammar_, *tokens_, end_of_input_, position, expected);
}

// ---------------------------------------------------------------------------
// Derivations for the tree builder
// ---------------------------------------------------------------------------
//
// To split [A → α X • β, j] in E_i we need every k with
//
//     [A → α • X β, j] in E_k    and    [X → γ •, k] in E_i.
//
// The completed items of E_i, grouped by left-hand symbol, give the
// candidates for k; `contains` checks the first condition.

std::pair<const LreChart::Completed*, const LreChart::Completed*>
LreChart::CompletedIndex::with_symbol(SymbolId symbol) const
{
    auto [begin, end] = std::equal_range(items.begin(), items.end(), Completed{symbol, 0, 0},
                                         [](const Completed& a, const Completed& b) { return a.symbol < b.symbol; });
    return {items.data() + (begin - items.begin()), items.data() + (end - items.begin())};
}

LreChart::CompletedIndex& LreChart::completed_index(int set_index) const
{
    if (completed_.size() < sets_.size()) completed_.resize(sets_.size());
    CompletedIndex& index = completed_[static_cast<std::size_t>(set_index)];
    if (index.built) return index;
    index.built = true;

    auto add = [&](RuleId rule, int origin) { index.items.push_back(Completed{grammar_->rule(rule).lhs, rule, origin}); };
    const LreSet& set = sets_[static_cast<std::size_t>(set_index)];
    for (const LreTuple& tuple : set.tuples) {
        const Lr0State& state = automaton_->state(tuple.state);
        for (int position : state.complete) {
            const auto p = static_cast<std::size_t>(position);
            const int slot = state.slot[p];
            if (slot < 0) {
                add(state.items[p].rule, set_index);  // an empty rule, predicted here
            } else {
                for (int origin : tuple.origins[static_cast<std::size_t>(slot)]) add(state.items[p].rule, origin);
            }
        }
    }
    for (const LeoCompletion& leo : set.leo_completions) add(leo.top_rule, leo.top_origin);
    // Group by symbol. The sort is stable, so the order within a group (and
    // with it, which parse of an ambiguous input comes first) stays the
    // order of the set. Then drop duplicates (the same item can be found
    // through two tuples); the groups are tiny, so a quadratic scan is fine.
    std::stable_sort(index.items.begin(), index.items.end(),
                     [](const Completed& a, const Completed& b) { return a.symbol < b.symbol; });
    std::size_t kept = 0;  // in place: items[0, kept) are the unique ones so far
    for (std::size_t i = 0; i < index.items.size(); ++i) {
        const Completed c = index.items[i];
        bool seen = false;
        for (std::size_t j = kept; j-- > 0 && index.items[j].symbol == c.symbol;) {
            seen = seen || (index.items[j].rule == c.rule && index.items[j].origin == c.origin);
        }
        if (!seen) index.items[kept++] = c;
    }
    index.items.resize(kept);
    index.leo_expanded.assign(set.leo_completions.size(), false);
    return index;
}

/// The recognizer jumped from the bottom of a Leo chain straight to its top
/// [rule → ... •, origin]. The tree goes through the items in between, so we
/// walk the chain from the bottom up, as Chart::expand_leo does, and record
/// the derivation of every item on the way:
///
///     [A1 → α1 B •, k1]    = [A1 → α1 • B, k1] in E_j    + the completed B
///     [A2 → α2 A1 •, k2]   = [A2 → α2 • A1, k2] in E_k1  + [A1 → α1 B •, k1]
///     ...                    up to the top item itself.
void LreChart::expand_leo_chains(int set_index, RuleId rule, int origin) const
{
    CompletedIndex& index = completed_index(set_index);
    const LreSet& set = sets_[static_cast<std::size_t>(set_index)];
    for (std::size_t c = 0; c < set.leo_completions.size(); ++c) {
        const LeoCompletion& leo = set.leo_completions[c];
        if (index.leo_expanded[c] || leo.top_rule != rule || leo.top_origin != origin) continue;
        index.leo_expanded[c] = true;

        // The bottom: every completed `symbol` with origin leo_set (one per
        // rule, if the grammar is ambiguous there).
        std::vector<ItemKey> children;
        auto [first, last] = index.with_symbol(leo.symbol);
        for (const Completed* c = first; c != last; ++c) {
            if (c->origin != leo.leo_set) continue;
            children.push_back(ItemKey{set_index, c->rule, static_cast<int>(grammar_->rule(c->rule).rhs.size()), c->origin});
        }
        int chain_set = leo.leo_set;
        SymbolId chain_symbol = leo.symbol;
        while (true) {
            const ItemKey parent = sets_[static_cast<std::size_t>(chain_set)].leo.at(chain_symbol)->predecessor;
            const ItemKey made{set_index, parent.rule, parent.dot + 1, parent.origin};
            std::vector<Derivation>& list = leo_derivations_[made];
            for (const ItemKey& child : children) {
                Derivation d;
                d.kind = Derivation::Kind::Subtree;
                d.predecessor = parent;
                d.child = child;
                bool known = std::any_of(list.begin(), list.end(), [&](const Derivation& other) {
                    return other.predecessor == d.predecessor && other.child == d.child;
                });
                if (!known) list.push_back(d);
            }
            if (parent.rule == rule && parent.origin == origin) break;  // that was the top
            children = {made};
            chain_set = parent.origin;
            chain_symbol = grammar_->rule(parent.rule).lhs;
        }
    }
}

void LreChart::derivations(const ItemKey& item, std::vector<Derivation>& out) const
{
    const Rule& rule = grammar_->rule(item.rule);
    const SymbolId symbol = rule.rhs[static_cast<std::size_t>(item.dot) - 1];  // the X before the dot
    const int i = item.set;

    if (grammar_->is_terminal(symbol)) {
        // A token: the predecessor is in the previous set.
        if (i > 0 && (*tokens_)[static_cast<std::size_t>(i) - 1].kind == symbol &&
            contains(i - 1, item.rule, item.dot - 1, item.origin)) {
            Derivation d;
            d.kind = Derivation::Kind::Token;
            d.predecessor = ItemKey{i - 1, item.rule, item.dot - 1, item.origin};
            d.token = i - 1;
            out.push_back(d);
        }
        return;
    }

    const std::size_t first = out.size();
    const CompletedIndex& index = completed_index(i);
    auto [first_completed, last_completed] = index.with_symbol(symbol);
    for (const Completed* c = first_completed; c != last_completed; ++c) {
        const int k = c->origin;
        if (k < item.origin || !contains(k, item.rule, item.dot - 1, item.origin)) continue;
        Derivation d;
        d.kind = Derivation::Kind::Subtree;
        d.predecessor = ItemKey{k, item.rule, item.dot - 1, item.origin};
        d.child = ItemKey{i, c->rule, static_cast<int>(grammar_->rule(c->rule).rhs.size()), k};
        out.push_back(d);
    }
    if (grammar_->symbol(symbol).nullable && contains(i, item.rule, item.dot - 1, item.origin)) {
        Derivation d;
        d.kind = Derivation::Kind::Empty;
        d.predecessor = ItemKey{i, item.rule, item.dot - 1, item.origin};
        d.symbol = symbol;
        out.push_back(d);
    }

    // Items on a Leo chain: add the derivations recorded by the chain walk,
    // unless the search above already found the same one.
    if (item.dot == static_cast<int>(rule.rhs.size())) {
        expand_leo_chains(i, item.rule, item.origin);
        if (auto found = leo_derivations_.find(item); found != leo_derivations_.end()) {
            for (const Derivation& d : found->second) {
                bool known = std::any_of(out.begin() + static_cast<std::ptrdiff_t>(first), out.end(),
                                         [&](const Derivation& other) {
                                             return other.kind == d.kind && other.predecessor == d.predecessor &&
                                                    other.child == d.child;
                                         });
                if (!known) out.push_back(d);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Dumps and statistics
// ---------------------------------------------------------------------------

std::string LreChart::dump() const
{
    auto line = [&](RuleId rule, int dot, const std::string& origins) {
        std::string text = "        " + grammar_->rule_to_string(rule, dot);
        if (text.size() < 48) text.resize(48, ' ');
        return text + "  " + origins + "\n";
    };
    std::string out;
    for (std::size_t i = 0; i < sets_.size(); ++i) {
        out += "E" + std::to_string(i);
        if (i > 0) out += "   (after " + describe_token(*grammar_, (*tokens_)[i - 1]) + ")";
        out += "\n";
        for (const LreTuple& tuple : sets_[i].tuples) {
            const Lr0State& state = automaton_->state(tuple.state);
            out += "    state " + std::to_string(tuple.state) + "\n";
            for (std::size_t p = 0; p < state.items.size(); ++p) {
                const int slot = state.slot[p];
                std::string origins;
                if (slot < 0) {
                    origins = std::to_string(i) + "  (predicted)";
                } else {
                    for (int origin : tuple.origins[static_cast<std::size_t>(slot)]) {
                        origins += (origins.empty() ? "" : ", ") + std::to_string(origin);
                    }
                }
                out += line(state.items[p].rule, state.items[p].dot, origins);
            }
        }
        for (const LeoCompletion& leo : sets_[i].leo_completions) {
            const int dot = static_cast<int>(grammar_->rule(leo.top_rule).rhs.size());
            out += "    Leo" + line(leo.top_rule, dot, std::to_string(leo.top_origin)).substr(7);
        }
    }
    return out;
}

LreStats LreChart::stats() const
{
    LreStats stats;
    stats.states = automaton_->state_count();
    for (std::size_t i = 0; i < sets_.size(); ++i) {
        const LreSet& set = sets_[i];
        stats.tuples += set.tuples.size();
        stats.largest_set = std::max(stats.largest_set, set.tuples.size());
        stats.items += set.leo_completions.size();
        for (const LreTuple& tuple : set.tuples) {
            const Lr0State& state = automaton_->state(tuple.state);
            stats.items += state.items.size() - static_cast<std::size_t>(state.slot_count);  // dot-0 items
            for (const std::vector<int>& origins : tuple.origins) {
                stats.origins += origins.size();
                stats.items += origins.size();
            }
        }
    }
    return stats;
}

std::string LreChart::summary() const
{
    LreStats s = stats();
    return "LRE chart: " + std::to_string(tokens_->size()) + " tokens, " + std::to_string(s.tuples) + " tuples, " +
           std::to_string(s.origins) + " stored origins, " + std::to_string(s.items) +
           " Earley items represented, largest set " + std::to_string(s.largest_set) + " tuples, " +
           std::to_string(s.states) + " LR(0) states built";
}

}  // namespace omni
