#include "earley/chart.hpp"

#include <set>

namespace omni {

namespace {
/// Packs (rule, dot, origin) into one 64-bit key for the duplicate check.
/// Bits: rule 20 | dot 12 | origin 32.
std::uint64_t item_key(RuleId rule, int dot, int origin)
{
    return (static_cast<std::uint64_t>(rule) << 44) | (static_cast<std::uint64_t>(dot) << 32) |
           static_cast<std::uint32_t>(origin);
}
}  // namespace

Chart::Chart(const Grammar& grammar, const std::vector<Token>& tokens, SourceLoc end_of_input)
    : grammar_(&grammar), tokens_(&tokens), end_of_input_(end_of_input), sets_(tokens.size() + 1)
{
}

Chart Chart::parse(const Grammar& grammar, const std::vector<Token>& tokens, SourceLoc end_of_input,
                   const ParseOptions& options)
{
    Chart chart(grammar, tokens, end_of_input);
    chart.recognize(options);
    return chart;
}

const Item& Chart::item(ItemRef ref) const
{
    return sets_[static_cast<std::size_t>(ref.set)].items[static_cast<std::size_t>(ref.index)];
}

std::pair<ItemRef, bool> Chart::add_item(int set_index, RuleId rule_id, int dot, int origin, const Link* link)
{
    EarleySet& set = sets_[static_cast<std::size_t>(set_index)];
    auto [it, inserted] = set.lookup.try_emplace(item_key(rule_id, dot, origin), static_cast<int>(set.items.size()));
    int index = it->second;
    if (inserted) {
        set.items.push_back(Item{rule_id, dot, origin, {}});
        const Rule& rule = grammar_->rule(rule_id);
        if (dot < static_cast<int>(rule.rhs.size()) && !grammar_->is_terminal(rule.rhs[static_cast<std::size_t>(dot)])) {
            set.waiting[rule.rhs[static_cast<std::size_t>(dot)]].push_back(index);
        }
    }
    if (link) {
        set.items[static_cast<std::size_t>(index)].links.push_back(*link);
    }
    return {ItemRef{set_index, index}, inserted};
}

// ---------------------------------------------------------------------------
// The main loop
// ---------------------------------------------------------------------------

void Chart::recognize(const ParseOptions& options)
{
    const int n = static_cast<int>(tokens_->size());
    add_item(0, grammar_->start_rule(), 0, 0, nullptr);

    for (int i = 0; i <= n; ++i) {
        // Process the items of Si in order. The operations append new items
        // to Si (predictor, completer) while we iterate, so we use an index
        // and re-read the size every round: this is Earley's "process the
        // states of Si in order" with a growing list as work queue.
        EarleySet& current = sets_[static_cast<std::size_t>(i)];
        for (std::size_t k = 0; k < current.items.size(); ++k) {
            ItemRef ref{i, static_cast<int>(k)};
            // Copy what we need: adding items may reallocate `items`.
            const RuleId rule_id = current.items[k].rule;
            const int dot = current.items[k].dot;
            const Rule& rule = grammar_->rule(rule_id);

            if (dot == static_cast<int>(rule.rhs.size())) {
                complete(ref, options);
            } else {
                SymbolId next = rule.rhs[static_cast<std::size_t>(dot)];
                if (grammar_->is_terminal(next)) {
                    scan(ref, next);
                } else {
                    predict(ref, next);
                }
            }
        }
        // If nothing could scan token i, no parse can continue: syntax error.
        if (i < n && sets_[static_cast<std::size_t>(i) + 1].items.empty()) {
            throw syntax_error(i);
        }
    }
    if (!accepting_item().valid()) {
        throw syntax_error(n);
    }
}

// ---------------------------------------------------------------------------
// The three operations
// ---------------------------------------------------------------------------

void Chart::predict(ItemRef ref, SymbolId symbol)
{
    const int i = ref.set;
    for (RuleId alternative : grammar_->symbol(symbol).rules) {
        add_item(i, alternative, 0, i, nullptr);  // dot-0 items need no links
    }
    // The nullable fix (Aycock & Horspool): if `symbol` can derive ε, the
    // item may also skip it right away.
    if (grammar_->symbol(symbol).nullable) {
        const Item& item = this->item(ref);
        Link link;
        link.kind = LinkKind::Nullable;
        link.predecessor = ref;
        link.symbol = symbol;
        add_item(i, item.rule, item.dot + 1, item.origin, &link);
    }
}

void Chart::scan(ItemRef ref, SymbolId terminal)
{
    const int i = ref.set;
    if (i >= static_cast<int>(tokens_->size()) || (*tokens_)[static_cast<std::size_t>(i)].kind != terminal) {
        return;
    }
    const Item& item = this->item(ref);
    Link link;
    link.kind = LinkKind::Scan;
    link.predecessor = ref;
    link.token = i;
    add_item(i + 1, item.rule, item.dot + 1, item.origin, &link);
}

void Chart::complete(ItemRef ref, const ParseOptions& options)
{
    const int i = ref.set;
    const int j = item(ref).origin;
    const SymbolId completed = grammar_->rule(item(ref).rule).lhs;

    // Leo's shortcut. Only for j < i: set Sj must be finished so that
    // "exactly one item waits for B" is a final fact.
    if (options.use_leo && j < i) {
        if (std::optional<LeoItem> leo = leo_item(j, completed)) {
            Link link;
            link.kind = LinkKind::Leo;
            link.cause = ref;
            link.symbol = completed;
            link.leo_set = j;
            int top_dot = static_cast<int>(grammar_->rule(leo->top_rule).rhs.size());
            add_item(i, leo->top_rule, top_dot, leo->top_origin, &link);
            return;
        }
    }

    // The ordinary completer. Copy the waiting list: when j == i (an empty
    // rule was completed) adding items may modify that very list.
    auto found = sets_[static_cast<std::size_t>(j)].waiting.find(completed);
    if (found == sets_[static_cast<std::size_t>(j)].waiting.end()) return;
    const std::vector<int> waiting = found->second;
    for (int index : waiting) {
        ItemRef parent{j, index};
        const Item& p = item(parent);
        Link link;
        link.kind = LinkKind::Complete;
        link.predecessor = parent;
        link.cause = ref;
        add_item(i, p.rule, p.dot + 1, p.origin, &link);
    }
}

// ---------------------------------------------------------------------------
// Leo's optimisation
// ---------------------------------------------------------------------------
//
// Suppose B was completed in Si with origin j. Look at the items of Sj that
// wait for B. If there is exactly ONE, and B is its LAST symbol,
//
//         [A → α • B, k]   in Sj,
//
// then completing B produces exactly one new item, [A → α B •, k], which is
// complete again, so the completer continues with A in Sk, and so on. Such
// a deterministic chain ends at some "topmost" item. Instead of walking the
// chain for every i (that is the quadratic cost), we compute the top once
// per (j, B), recursively through (k, A), and memoise it.
std::optional<LeoItem> Chart::leo_item(int j, SymbolId symbol)
{
    {
        EarleySet& set = sets_[static_cast<std::size_t>(j)];
        auto memo = set.leo.find(symbol);
        if (memo != set.leo.end()) return memo->second;
        // Mark "in progress" with a temporary "no chain". If a cyclic grammar
        // leads back here, the inner call simply stops the chain early,
        // which is still correct (just a bit less of a shortcut).
        set.leo[symbol] = std::nullopt;
    }

    std::optional<LeoItem> result;
    const EarleySet& set = sets_[static_cast<std::size_t>(j)];
    auto waiting = set.waiting.find(symbol);
    if (waiting != set.waiting.end() && waiting->second.size() == 1) {
        ItemRef only{j, waiting->second.front()};
        const Item parent = item(only);  // copy: the recursion may grow maps
        const Rule& rule = grammar_->rule(parent.rule);
        bool penultimate = parent.dot + 1 == static_cast<int>(rule.rhs.size());
        if (penultimate) {
            // Completing B completes `parent`'s rule A. Does A in turn start
            // a deterministic chain in its origin set?
            std::optional<LeoItem> above = leo_item(parent.origin, rule.lhs);
            if (above) {
                result = LeoItem{above->top_rule, above->top_origin, only};
            } else {
                result = LeoItem{parent.rule, parent.origin, only};
            }
        }
    }
    sets_[static_cast<std::size_t>(j)].leo[symbol] = result;
    return result;
}

// The recognizer skipped the items in the middle of a Leo chain. To build a
// parse tree we need them, so we re-create them now. Walking down from the
// bottom (the completed B at the end of the input range) we create, in Si,
//
//     [A1 → α1 B •, k1]       with link (predecessor in Sj, child B)
//     [A2 → α2 A1 •, k2]      with link (predecessor in Sk1, child A1)
//     ...
//
// until the next step would produce the topmost item itself; the link of
// that last step replaces the Leo link. Items that receive a new link are
// reported in `touched`.
Link Chart::expand_leo(ItemRef top_ref, const Link& leo, std::vector<ItemRef>& touched)
{
    const int i = top_ref.set;
    const RuleId top_rule = item(top_ref).rule;
    const int top_origin = item(top_ref).origin;

    ItemRef child = leo.cause;
    int chain_set = leo.leo_set;
    SymbolId chain_symbol = leo.symbol;
    while (true) {
        const std::optional<LeoItem>& level = sets_[static_cast<std::size_t>(chain_set)].leo.at(chain_symbol);
        ItemRef predecessor = level->predecessor;
        const Item parent = item(predecessor);  // copy, add_item may reallocate

        Link link;
        link.kind = LinkKind::Complete;
        link.predecessor = predecessor;
        link.cause = child;
        if (parent.rule == top_rule && parent.origin == top_origin) {
            return link;  // the next step would produce the topmost item itself
        }

        // Re-create the intermediate completed item in Si (it may also exist
        // already, if it was reached in an ordinary way as well).
        ItemRef middle = add_item(i, parent.rule, parent.dot + 1, parent.origin, nullptr).first;
        Item& middle_item = sets_[static_cast<std::size_t>(i)].items[static_cast<std::size_t>(middle.index)];
        if (!has_link(middle_item, link)) {
            middle_item.links.push_back(link);
            touched.push_back(middle);
        }

        child = middle;
        chain_set = parent.origin;
        chain_symbol = grammar_->rule(parent.rule).lhs;
    }
}

bool Chart::has_link(const Item& item, const Link& link)
{
    for (const Link& existing : item.links) {
        if (existing.kind == link.kind && existing.predecessor.set == link.predecessor.set &&
            existing.predecessor.index == link.predecessor.index && existing.cause.set == link.cause.set &&
            existing.cause.index == link.cause.index && existing.token == link.token &&
            existing.symbol == link.symbol) {
            return true;
        }
    }
    return false;
}

// A depth-first search over the links, starting at the accepting item. It is
// written with an explicit stack instead of recursion because the chains can
// be as long as the input. Expanding a Leo link may add links to items that
// were visited before, so for every item we remember how many of its links
// have been handled, and visit it again when it gets new ones.
void Chart::expand_leo_links()
{
    ItemRef accept = accepting_item();
    if (!accept.valid()) return;

    std::unordered_map<std::uint64_t, std::size_t> handled;  // item -> links handled so far
    std::vector<ItemRef> stack{accept};
    while (!stack.empty()) {
        ItemRef ref = stack.back();
        stack.pop_back();
        std::uint64_t key = (static_cast<std::uint64_t>(ref.set) << 32) | static_cast<std::uint32_t>(ref.index);
        std::size_t& done = handled[key];  // references into an unordered_map survive rehashing
        while (done < item(ref).links.size()) {
            std::size_t index = done++;
            Link link = item(ref).links[index];
            if (link.kind == LinkKind::Leo) {
                std::vector<ItemRef> touched;
                link = expand_leo(ref, link, touched);
                link.redundant = has_link(item(ref), link);
                sets_[static_cast<std::size_t>(ref.set)].items[static_cast<std::size_t>(ref.index)].links[index] = link;
                stack.insert(stack.end(), touched.begin(), touched.end());
            }
            if (link.redundant) continue;
            if (link.predecessor.valid()) stack.push_back(link.predecessor);
            if (link.cause.valid()) stack.push_back(link.cause);
        }
    }
}

// ---------------------------------------------------------------------------
// Results, errors, dumps
// ---------------------------------------------------------------------------

ItemRef Chart::accepting_item() const
{
    const EarleySet& last = sets_.back();
    auto it = last.lookup.find(item_key(grammar_->start_rule(), 1, 0));
    if (it == last.lookup.end()) return {};
    return ItemRef{static_cast<int>(sets_.size()) - 1, it->second};
}

// ---------------------------------------------------------------------------
// The ParseForest interface: derivations are simply the links
// ---------------------------------------------------------------------------

ItemKey Chart::root_item() const
{
    ItemRef ref = accepting_item();
    return ItemKey{ref.set, grammar_->start_rule(), 1, 0};
}

void Chart::derivations(const ItemKey& key, std::vector<Derivation>& out) const
{
    const EarleySet& set = sets_[static_cast<std::size_t>(key.set)];
    auto found = set.lookup.find(item_key(key.rule, key.dot, key.origin));
    if (found == set.lookup.end()) return;
    auto as_key = [&](ItemRef ref) {
        const Item& item = this->item(ref);
        return ItemKey{ref.set, item.rule, item.dot, item.origin};
    };
    for (const Link& link : set.items[static_cast<std::size_t>(found->second)].links) {
        if (link.redundant) continue;
        Derivation d;
        d.predecessor = as_key(link.predecessor);
        switch (link.kind) {
        case LinkKind::Scan:
            d.kind = Derivation::Kind::Token;
            d.token = link.token;
            break;
        case LinkKind::Complete:
            d.kind = Derivation::Kind::Subtree;
            d.child = as_key(link.cause);
            break;
        case LinkKind::Nullable:
            d.kind = Derivation::Kind::Empty;
            d.symbol = link.symbol;
            break;
        case LinkKind::Leo:
            continue;  // expand_leo_links (prepare_for_trees) replaced the reachable ones
        }
        out.push_back(d);
    }
}

Error Chart::syntax_error(int position) const
{
    // Every item in S(position) with a terminal after the dot tells us a
    // token that would have been fine here.
    std::set<std::string> expected;
    for (const Item& item : sets_[static_cast<std::size_t>(position)].items) {
        const Rule& rule = grammar_->rule(item.rule);
        if (item.dot < static_cast<int>(rule.rhs.size())) {
            SymbolId next = rule.rhs[static_cast<std::size_t>(item.dot)];
            if (grammar_->is_terminal(next)) expected.insert(grammar_->symbol(next).name);
        }
    }
    return omni::syntax_error(*grammar_, *tokens_, end_of_input_, position, expected);
}

std::string Chart::dump() const
{
    std::string out;
    for (std::size_t i = 0; i < sets_.size(); ++i) {
        out += "S" + std::to_string(i);
        if (i > 0) out += "   (after " + describe_token(*grammar_, (*tokens_)[i - 1]) + ")";
        out += "\n";
        for (const Item& item : sets_[i].items) {
            std::string line = "    " + grammar_->rule_to_string(item.rule, item.dot);
            if (line.size() < 44) line.resize(44, ' ');
            out += line + "  " + std::to_string(item.origin);
            if (item.links.size() > 1) out += "   (" + std::to_string(item.links.size()) + " ways)";
            out += "\n";
        }
    }
    return out;
}

std::string Chart::summary() const
{
    ChartStats s = stats();
    return "Earley chart: " + std::to_string(tokens_->size()) + " tokens, " + std::to_string(s.items) + " items, " +
           std::to_string(s.links) + " links, largest set " + std::to_string(s.largest_set) + " items";
}

ChartStats Chart::stats() const
{
    ChartStats stats;
    for (const EarleySet& set : sets_) {
        stats.items += set.items.size();
        stats.largest_set = std::max(stats.largest_set, set.items.size());
        for (const Item& item : set.items) stats.links += item.links.size();
    }
    return stats;
}

}  // namespace omni
