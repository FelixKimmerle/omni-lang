// =============================================================================
// earley/parse_tree.hpp — picking one parse tree out of the chart
// =============================================================================
//
// After recognition, the Earley sets describe *every* parse of the input at
// once (see forest.hpp). For an ambiguous grammar such as
//
//     Expr ::= Expr "-" Expr | NUMBER
//
// the input 1 - 2 - 3 has two trees, (1-2)-3 and 1-(2-3). A compiler needs
// exactly one. We build it top-down, starting at the root item:
//
//   * A completed item [A → X1 ... Xn •, j] in set i becomes a Rule node
//     that covers tokens j..i-1. Its children come from its derivations:
//     a derivation gives the LAST child (a token, a subtree or an empty
//     subtree) and the predecessor item, which in turn gives the child
//     before, and so on back to the dot-0 item.
//   * If an item has several derivations (ambiguity), we try them in order
//     and take the first one that survives the *disambiguation filters*.
//
// The tree builder does not care which recognizer produced the sets: it
// only calls ParseForest::derivations.
//
// The filters implement `%left`, `%right`, `%nonassoc` and `%prec`, in the
// style of SDF/yacc "priorities": a rule with precedence p must not have, at
// its leftmost or rightmost child position, a subtree built by a rule with
// lower precedence (it binds more loosely, so it would need parentheses).
// For equal precedence, associativity decides which side may nest:
//
//     %left:      (a - b) - c   allowed     a - (b - c)  rejected
//     %right:     a ^ (b ^ c)   allowed     (a ^ b) ^ c  rejected
//     %nonassoc:  neither side may nest, so a < b < c is an error
//
// If two or more alternatives survive, the grammar is genuinely ambiguous
// for this input: we take the first one and record a warning.
//
// Results are memoised per item, so every item is turned into a subtree at
// most once. That keeps the work polynomial even when there are
// exponentially many trees (grammar UBDA in the thesis).
#pragma once

#include "earley/forest.hpp"

#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace omni {

struct ParseNode {
    enum class Kind {
        Token,  // a leaf: one token of the input
        Rule,   // an application of a grammar rule; one child per rhs symbol
        List,   // the flattened result of an EBNF helper (X*, X+, X?)
    };
    Kind kind = Kind::Token;
    RuleId rule = -1;      // Rule nodes
    SymbolId symbol = -1;  // the grammar symbol this node stands for
    int token = -1;        // Token nodes: index into the token vector
    int begin = 0;         // the node covers tokens [begin, end)
    int end = 0;
    std::vector<const ParseNode*> children;
};

class ParseTree {
public:
    /// Builds the tree. Needs a non-const forest because of
    /// ParseForest::prepare_for_trees. Throws `Error` if every parse was
    /// rejected by the disambiguation filters (e.g. `a < b < c` with
    /// %nonassoc).
    static ParseTree build(ParseForest& forest);

    const ParseNode& root() const { return *root_; }
    const Grammar& grammar() const { return *grammar_; }
    const std::vector<Token>& tokens() const { return *tokens_; }
    /// Ambiguities that were resolved by "take the first parse".
    const std::vector<std::string>& warnings() const { return warnings_; }

    /// Location of the first token of a node (or the end of input for an
    /// empty node at the very end).
    SourceLoc loc_of(const ParseNode& node) const;
    /// The tree as indented text (for --dump-tree). `note`, if given, adds
    /// text to the line of every node (the type checker shows types this way).
    std::string dump(const std::function<std::string(const ParseNode&)>& note = {}) const;

private:
    friend class TreeBuilder;
    ParseTree() = default;

    const Grammar* grammar_ = nullptr;
    const std::vector<Token>* tokens_ = nullptr;
    SourceLoc end_of_input_;
    std::deque<ParseNode> nodes_;  // owns all nodes; a deque never moves its elements
    const ParseNode* root_ = nullptr;
    std::vector<std::string> warnings_;
};

}  // namespace omni
