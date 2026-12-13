// =============================================================================
// earley/forest.hpp — what the tree builder needs from a recognizer
// =============================================================================
//
// omni has two recognizers:
//
//   * Chart     (chart.hpp)  Earley's algorithm, one item at a time, with
//                            explicit links. The reference implementation:
//                            closest to the thesis and easiest to follow.
//   * LreChart  (lre.hpp)    McLean & Horspool's "A Faster Earley Parser":
//                            the same sets, stored compactly as LR(0) states
//                            plus origin lists. Several times fewer
//                            operations, and the default.
//
// Both describe the same mathematical object: for every position i the set
// of Earley items [A → α • β, j] that are consistent with the first i tokens.
// Together, these sets contain every parse tree of the input. They are a
// *parse forest* in implicit form.
//
// The tree builder (parse_tree.hpp) only needs to ask one question about
// that forest:
//
//     In which ways can the item [A → X1 ... Xd • β, j] in set i be derived?
//
// Each answer (a Derivation) names the item one step to the left,
// [A → X1 ... Xd-1 • Xd β, j] in some set k, plus the subtree for Xd:
//
//     Token     Xd is a terminal: it is token k (and k = i - 1)
//     Subtree   Xd is a nonterminal: the completed item [Xd → γ •, k] in set i
//     Empty     Xd is nullable and derives the empty string (k = i)
//
// The Earley chart answers by reading the links it stored. The LRE chart
// stores no links and answers by searching its sets (see lre.cpp). Hiding
// that difference behind this interface is what lets one tree builder,
// with its filters and ambiguity reports, serve both recognizers.
#pragma once

#include "grammar/grammar.hpp"
#include "lexer/lexer.hpp"

#include <cstddef>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace omni {

/// An Earley item together with the set it lives in.
struct ItemKey {
    int set = -1;
    RuleId rule = -1;
    int dot = 0;
    int origin = 0;

    bool valid() const { return set >= 0; }
    bool operator==(const ItemKey&) const = default;
};

struct ItemKeyHash {
    std::size_t operator()(const ItemKey& key) const
    {
        std::size_t h = std::hash<int>()(key.set);
        for (int part : {key.rule, key.dot, key.origin}) h = h * 1000003u ^ std::hash<int>()(part);
        return h;
    }
};

/// One way of deriving an item: the item with the dot one step further
/// left, plus the last child. See the comment at the top of this file.
struct Derivation {
    enum class Kind { Token, Subtree, Empty };
    Kind kind = Kind::Token;
    ItemKey predecessor;
    int token = -1;         // Token: index of the token
    ItemKey child;          // Subtree: the completed item for the last child
    SymbolId symbol = -1;   // Empty: the nullable symbol that derives ε
};

enum class ParserKind {
    Lre,     // McLean & Horspool: LR(0) states in the sets (lre.hpp), the default
    Earley,  // plain Earley items with links (chart.hpp), the reference
};

struct ParseOptions {
    ParserKind parser = ParserKind::Lre;
    bool use_leo = true;  // Leo's right-recursion optimisation, in both recognizers
};

/// The result of a recognizer, as seen by the tree builder.
class ParseForest {
public:
    virtual ~ParseForest() = default;

    virtual const Grammar& grammar() const = 0;
    virtual const std::vector<Token>& tokens() const = 0;
    virtual SourceLoc end_of_input() const = 0;

    /// The item [<start> → Start •, 0] in the last set: the root of every tree.
    virtual ItemKey root_item() const = 0;

    /// Appends every derivation of `item` (which must be in the forest and
    /// have dot > 0) to `out`.
    virtual void derivations(const ItemKey& item, std::vector<Derivation>& out) const = 0;

    /// Called once before the first derivations() call. The Earley chart
    /// uses it to expand its Leo links; the default does nothing.
    virtual void prepare_for_trees() {}

    /// The sets, in a readable form (for --dump-chart).
    virtual std::string dump() const = 0;
    /// One line of size statistics (for --stats).
    virtual std::string summary() const = 0;
};

// -- shared by both recognizers -----------------------------------------------

/// `"+"` for a literal token, `NAME 'x'` for a named one.
std::string describe_token(const Grammar& grammar, const Token& token);

/// "unexpected X, expected one of: ..." at token `position` (or at the end
/// of the input). `expected` holds the names of the acceptable terminals.
Error syntax_error(const Grammar& grammar, const std::vector<Token>& tokens, SourceLoc end_of_input, int position,
                   const std::set<std::string>& expected);

}  // namespace omni
