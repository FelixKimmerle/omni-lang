#include "earley/parse_tree.hpp"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <optional>
#include <set>
#include <unordered_map>

namespace omni {

/// Does the actual work of ParseTree::build. One instance per tree.
class TreeBuilder {
public:
    TreeBuilder(const ParseForest& forest, ParseTree& tree) : forest_(forest), grammar_(forest.grammar()), tree_(tree)
    {
        token_nodes_.assign(forest.tokens().size(), nullptr);
        // Roughly a few items per token end up in the tree: reserving avoids
        // rehashing the memo tables again and again as they grow.
        memo_.reserve(forest.tokens().size() * 4);
    }

    const ParseNode* build_root()
    {
        std::optional<Children> children = children_of(forest_.root_item());
        if (!children) {
            throw Error(forest_.tokens().empty() ? forest_.end_of_input() : forest_.tokens().front().loc,
                        "the input can be parsed, but every parse was rejected by the precedence and "
                        "associativity annotations (for example a %nonassoc operator used twice in a row)");
        }
        const ParseNode* root = (*children)->head;  // <start> → Start: the only child is the real root
        fill_lists(root);
        return root;
    }

private:
    // -- children as shared lists -----------------------------------------------
    //
    // The children of an item grow one at a time, from left to right: the
    // item [A → X Y • Z] has the children of [A → X • Y Z] plus one for Y.
    // Copying a vector for every step would cost O(n) per item, and O(n²)
    // for a list X* of n elements, whose helper rule L ::= L X has an item
    // per element. Instead the children are a linked list in REVERSE order
    // (newest first), as in Lisp: adding a child creates one cell that
    // points to the shared, unchanged rest. Every item's children cost O(1),
    // however many items share a prefix.
    struct Cell {
        const ParseNode* head;
        const Cell* tail;  // the children before `head`; nullptr: none
    };
    using Children = const Cell*;  // nullptr: no children

    std::deque<Cell> cells_;  // owns all cells; a deque never moves its elements

    Children cons(const ParseNode* head, Children tail)
    {
        cells_.push_back(Cell{head, tail});
        return &cells_.back();
    }

    /// The children in order, as a vector (for Rule nodes: a few elements).
    static std::vector<const ParseNode*> to_vector(Children children)
    {
        std::vector<const ParseNode*> out;
        for (Children c = children; c; c = c->tail) out.push_back(c->head);
        std::reverse(out.begin(), out.end());
        return out;
    }

    /// The elements of each List node, newest first, until fill_lists turns
    /// them into the node's `children` vector. Only lists that are part of
    /// the final tree get a vector: the intermediate lists L ::= L X built
    /// on the way (one per element) never do, which keeps the work linear.
    std::unordered_map<const ParseNode*, Children> list_elements_;

    void fill_lists(const ParseNode* root)
    {
        std::vector<const ParseNode*> work{root};  // an explicit stack: trees can be deep
        while (!work.empty()) {
            const ParseNode* node = work.back();
            work.pop_back();
            if (node->kind == ParseNode::Kind::List) {
                auto pending = list_elements_.find(node);
                if (pending != list_elements_.end()) {
                    const_cast<ParseNode*>(node)->children = to_vector(pending->second);  // nodes are ours
                    list_elements_.erase(pending);
                }
            }
            for (const ParseNode* child : node->children) work.push_back(child);
        }
    }

    // -- the memo table ---------------------------------------------------------
    //
    // Per item: its children (or "no valid derivation"), and for completed
    // items the node made from them. While an item is being computed it is
    // marked InProgress. Meeting an in-progress item again means we went
    // around a cycle (only possible in grammars like A ::= A | ..., which
    // have infinitely many trees); that path is cut. A failure that was
    // caused by such a cut is not memoised (the entry goes back to Unknown),
    // because it might succeed when reached on another path.
    enum class Status : std::uint8_t { Unknown, InProgress, Done };
    struct Memo {
        Status status = Status::Unknown;
        bool ok = false;               // Done: is there a valid derivation?
        Children children = nullptr;   // Done and ok: the children
        const ParseNode* node = nullptr;  // completed items: the node, once made
    };

    /// A hash table with OPEN ADDRESSING: all entries live in one array, and
    /// a key that finds its slot taken tries the next one (linear probing).
    /// Compared to std::unordered_map, which allocates a separate node per
    /// entry, a lookup touches one cache line instead of following pointers,
    /// and inserting allocates nothing until the table grows. The tree
    /// builder makes millions of lookups on large inputs, so this matters.
    class MemoTable {
    public:
        void reserve(std::size_t expected)
        {
            std::size_t capacity = 64;
            while (capacity < 2 * expected) capacity *= 2;  // at most half full
            if (capacity > slots_.size()) rehash(capacity);
        }

        /// The entry for `key`, created as Unknown if it is not there. The
        /// reference is valid until the next call (the table may grow).
        Memo& operator[](const ItemKey& key)
        {
            if (2 * (used_ + 1) > slots_.size()) rehash(std::max<std::size_t>(64, 2 * slots_.size()));
            Slot& slot = probe(key);
            if (!slot.used) {
                slot.used = true;
                slot.key = key;
                ++used_;
            }
            return slot.memo;
        }

    private:
        struct Slot {
            bool used = false;
            ItemKey key{};
            Memo memo;
        };
        std::vector<Slot> slots_;
        std::size_t used_ = 0;

        /// The slot holding `key`, or the empty slot where it belongs.
        Slot& probe(const ItemKey& key)
        {
            const std::size_t mask = slots_.size() - 1;  // the size is a power of two
            // Mix the bits (Fibonacci hashing), so that similar keys spread out.
            std::size_t i = (ItemKeyHash()(key) * 0x9E3779B97F4A7C15ull >> 20) & mask;
            while (slots_[i].used && !(slots_[i].key == key)) i = (i + 1) & mask;
            return slots_[i];
        }

        void rehash(std::size_t capacity)
        {
            std::vector<Slot> old(capacity);
            old.swap(slots_);
            for (Slot& slot : old) {
                if (slot.used) probe(slot.key) = std::move(slot);
            }
        }
    };

    MemoTable memo_;
    std::vector<const ParseNode*> token_nodes_;
    bool cycle_cut_ = false;
    std::deque<std::vector<Derivation>> buffers_;  // a deque: growing it keeps references valid
    std::size_t depth_ = 0;
    std::set<std::string> reported_;

    const ParseForest& forest_;
    const Grammar& grammar_;
    ParseTree& tree_;

    // -- the recursive construction ------------------------------------------

    /// The children recognised so far by `item`, i.e. one subtree per symbol
    /// left of the dot. nullopt if every derivation was filtered out.
    std::optional<Children> children_of(const ItemKey& item)
    {
        if (item.dot == 0) return Children{nullptr};  // nothing recognised yet

        Memo& memo = memo_[item];
        if (memo.status == Status::InProgress) {
            cycle_cut_ = true;
            return std::nullopt;
        }
        if (memo.status == Status::Done) return memo.ok ? std::optional<Children>(memo.children) : std::nullopt;
        memo.status = Status::InProgress;
        const bool outer_cut = cycle_cut_;
        cycle_cut_ = false;

        // One derivation buffer per recursion depth, reused across items:
        // a fresh vector per item would be a malloc and a free each time.
        if (buffers_.size() <= depth_) buffers_.emplace_back();
        std::vector<Derivation>& derivations = buffers_[depth_];
        derivations.clear();
        forest_.derivations(item, derivations);
        ++depth_;

        std::optional<Children> result;
        int alternatives = 0;
        // Empty derivations are only a fallback: the same empty child is
        // usually also reachable as a completed subtree, and counting both
        // would report an ambiguity that is not really there.
        for (bool empty_pass : {false, true}) {
            if (empty_pass && result) break;
            for (const Derivation& derivation : derivations) {
                if ((derivation.kind == Derivation::Kind::Empty) != empty_pass) continue;

                std::optional<Children> prefix = children_of(derivation.predecessor);
                if (!prefix) continue;
                const ParseNode* last = last_child(derivation, item.rule, item.dot - 1, item.set);
                if (!last) continue;

                ++alternatives;
                if (!result) result = cons(last, *prefix);
            }
        }
        --depth_;
        if (alternatives > 1) report_ambiguity(item, alternatives);

        Memo& done = memo_[item];  // look it up again: the recursion may have grown the table
        if (result || !cycle_cut_) {
            done.status = Status::Done;
            done.ok = result.has_value();
            done.children = result.value_or(nullptr);
        } else {
            done.status = Status::Unknown;  // failed only because of a cycle cut: retry later
        }
        cycle_cut_ = outer_cut || cycle_cut_;
        return result;
    }

    /// The child that `derivation` adds at position `slot` of `rule`, or
    /// nullptr if there is none that passes the filters.
    const ParseNode* last_child(const Derivation& derivation, RuleId rule, int slot, int position)
    {
        switch (derivation.kind) {
        case Derivation::Kind::Token:
            return token_node(derivation.token);
        case Derivation::Kind::Subtree:
            if (!priority_allows(rule, slot, derivation.child.rule)) return nullptr;
            return node_for_completed(derivation.child);
        case Derivation::Kind::Empty:
            return empty_node(derivation.symbol, position);
        }
        return nullptr;
    }

    /// The subtree for a completed item.
    const ParseNode* node_for_completed(const ItemKey& item)
    {
        if (const ParseNode* node = memo_[item].node) return node;
        std::optional<Children> children = children_of(item);
        if (!children) return nullptr;
        const ParseNode* node = make_rule_node(item.rule, item.origin, item.set, *children);
        memo_[item].node = node;
        return node;
    }

    // -- disambiguation -------------------------------------------------------

    /// May a subtree built by `child` appear at position `slot` of `parent`?
    bool priority_allows(RuleId parent_id, int slot, RuleId child_id) const
    {
        const Rule& parent = grammar_.rule(parent_id);
        const Rule& child = grammar_.rule(child_id);
        if (parent.precedence < 0 || child.precedence < 0) return true;  // not an operator pair

        const int last = static_cast<int>(parent.rhs.size()) - 1;
        const bool leftmost = slot == 0;
        const bool rightmost = slot == last;
        if (!leftmost && !rightmost) return true;  // e.g. the middle of  "(" Expr ")"

        if (child.precedence < parent.precedence) return false;  // looser child: needs parentheses
        if (child.precedence > parent.precedence) return true;   // tighter child: fine

        switch (parent.assoc) {  // equal precedence
        case Assoc::Left: return !rightmost;  // (a - b) - c
        case Assoc::Right: return !leftmost;  // a ^ (b ^ c)
        case Assoc::NonAssoc: return false;   // a < b < c is rejected
        case Assoc::None: return true;
        }
        return true;
    }

    void report_ambiguity(const ItemKey& item, int alternatives)
    {
        std::string where = item.origin < static_cast<int>(forest_.tokens().size())
                                ? forest_.tokens()[static_cast<std::size_t>(item.origin)].loc.to_string()
                                : forest_.end_of_input().to_string();
        std::string text = where + ": ambiguous input, " + std::to_string(alternatives) + " ways to parse " +
                           grammar_.rule_to_string(item.rule, item.dot) + "; the first one was taken";
        if (reported_.insert(text).second) tree_.warnings_.push_back(text);
    }

    // -- node construction ----------------------------------------------------

    ParseNode* new_node()
    {
        tree_.nodes_.emplace_back();
        return &tree_.nodes_.back();
    }

    const ParseNode* token_node(int token)
    {
        const ParseNode*& cached = token_nodes_[static_cast<std::size_t>(token)];
        if (!cached) {
            ParseNode* node = new_node();
            node->kind = ParseNode::Kind::Token;
            node->token = token;
            node->symbol = forest_.tokens()[static_cast<std::size_t>(token)].kind;
            node->begin = token;
            node->end = token + 1;
            cached = node;
        }
        return cached;
    }

    /// An empty subtree for a nullable symbol, following the epsilon rules
    /// chosen by Grammar::compute_nullable (which guarantees termination).
    const ParseNode* empty_node(SymbolId symbol, int position)
    {
        const Symbol& s = grammar_.symbol(symbol);
        if (s.list_kind != ListKind::None) {
            ParseNode* list = new_node();
            list->kind = ParseNode::Kind::List;
            list->symbol = symbol;
            list->begin = list->end = position;
            return list;
        }
        Children children = nullptr;
        for (SymbolId part : grammar_.rule(s.epsilon_rule).rhs) children = cons(empty_node(part, position), children);
        return make_rule_node(s.epsilon_rule, position, position, children);
    }

    /// Makes a Rule node, or a List node for the EBNF helpers. The helpers are
    /// left-recursive (L ::= L X, or L ::= L sep X), so the inner list is the
    /// first child and we only need to append the last element. Separators
    /// are dropped: a list node holds only the elements.
    const ParseNode* make_rule_node(RuleId rule_id, int begin, int end, Children children)
    {
        const Rule& rule = grammar_.rule(rule_id);
        ParseNode* node = new_node();
        node->symbol = rule.lhs;
        node->begin = begin;
        node->end = end;
        if (grammar_.symbol(rule.lhs).list_kind == ListKind::None) {
            node->kind = ParseNode::Kind::Rule;
            node->rule = rule_id;
            node->children = to_vector(children);
            return node;
        }
        node->kind = ParseNode::Kind::List;
        // `children` is newest first: children->head is the last rhs symbol.
        Children elements = nullptr;
        const std::size_t n = rule.rhs.size();
        auto elements_of = [&](const ParseNode* list) {
            auto found = list_elements_.find(list);
            return found == list_elements_.end() ? nullptr : found->second;
        };
        if (n == 3) {  // L ::= L sep X
            elements = cons(children->head, elements_of(children->tail->tail->head));
        } else if (n == 2) {  // L ::= L X
            elements = cons(children->head, elements_of(children->tail->head));
        } else if (n == 1 && rule.rhs[0] == grammar_.symbol(rule.lhs).list_element) {  // L ::= X
            elements = cons(children->head, nullptr);
        } else if (n == 1) {  // {X sep}* ::= {X sep}+ : the same elements
            elements = elements_of(children->head);
        }  // L ::= ε : no elements
        if (elements) list_elements_[node] = elements;
        return node;
    }
};

// ---------------------------------------------------------------------------
// ParseTree
// ---------------------------------------------------------------------------

ParseTree ParseTree::build(ParseForest& forest)
{
    ParseTree tree;
    tree.grammar_ = &forest.grammar();
    tree.tokens_ = &forest.tokens();
    tree.end_of_input_ = forest.end_of_input();
    forest.prepare_for_trees();
    TreeBuilder builder(forest, tree);
    tree.root_ = builder.build_root();
    return tree;
}

SourceLoc ParseTree::loc_of(const ParseNode& node) const
{
    if (node.begin < static_cast<int>(tokens_->size())) return (*tokens_)[static_cast<std::size_t>(node.begin)].loc;
    return end_of_input_;
}

namespace {
using Note = std::function<std::string(const ParseNode&)>;

void dump_node(const ParseTree& tree, const ParseNode& node, const std::string& name, int depth, const Note& note,
               std::string& out)
{
    const Grammar& grammar = tree.grammar();
    out += std::string(static_cast<std::size_t>(depth) * 2, ' ');
    if (!name.empty()) out += name + ": ";
    switch (node.kind) {
    case ParseNode::Kind::Token:
        out += grammar.symbol(node.symbol).name + "  '" + tree.tokens()[static_cast<std::size_t>(node.token)].text + "'\n";
        return;
    case ParseNode::Kind::List:
        out += grammar.symbol(node.symbol).name + "  (" + std::to_string(node.children.size()) + " elements)\n";
        for (const ParseNode* child : node.children) dump_node(tree, *child, "", depth + 1, note, out);
        return;
    case ParseNode::Kind::Rule: {
        const Rule& rule = grammar.rule(node.rule);
        out += grammar.symbol(rule.lhs).name;
        out += rule.label.empty() ? "  (" + grammar.rule_to_string(rule.id) + ")" : "  => " + rule.label;
        if (note) out += note(node);
        out += "\n";
        for (std::size_t i = 0; i < node.children.size(); ++i) {
            dump_node(tree, *node.children[i], rule.child_names[i], depth + 1, note, out);
        }
        return;
    }
    }
}
}  // namespace

std::string ParseTree::dump(const Note& note) const
{
    std::string out;
    dump_node(*this, *root_, "", 0, note, out);
    return out;
}

}  // namespace omni
