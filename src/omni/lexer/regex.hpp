// =============================================================================
// lexer/regex.hpp — a tiny regular-expression engine (Thompson NFA)
// =============================================================================
//
// The tokens of a language are described by regular expressions in the .lang
// file, e.g.   NUMBER = /[0-9]+/;   Because the language is only known at run
// time, we cannot use a lexer generator such as flex. Instead we do what flex
// does internally, just at run time:
//
//   1. Translate every token's regex into a *nondeterministic finite
//      automaton* (NFA) with Thompson's construction.
//   2. Join all of them under one common start state. Every token's final
//      state is marked with the token's number ("accept id").
//   3. To find the next token, simulate the NFA on the input and remember the
//      *longest* prefix that reaches an accepting state ("maximal munch").
//      If several tokens accept the same longest prefix, the one with the
//      smallest accept id wins (this is how keywords beat identifiers).
//
// Thompson's construction in one picture. Each regex becomes a *fragment*
// with exactly one entry state and one exit state; fragments are glued
// together with ε-edges (edges that consume no input):
//
//     literal a:   (s) --a--> (e)
//     AB:          [A] --ε--> [B]
//     A|B:         (s) --ε--> [A] --ε--> (e)
//                  (s) --ε--> [B] --ε--> (e)
//     A*:          (s) --ε--> [A] --ε--> (e),  (s) --ε--> (e),  A.exit --ε--> A.entry
//
// Simulating an NFA means tracking the *set* of states we could be in. This
// runs in O(input length × number of states) and never backtracks, unlike the
// regex engines of many languages, which can take exponential time.
//
// Supported syntax (enough for tokens of programming languages):
//     a        a literal byte          .        any byte except newline
//     [abc]    one of these bytes      [a-z]    a range      [^...]  negation
//     \d \w \s digits, word bytes, whitespace (also usable inside [...])
//     \n \t \r \\ \/ \. \* ...  escaped bytes
//     AB  A|B  A*  A+  A?  (A)
// Bytes are matched individually; UTF-8 text simply is a sequence of bytes.
#pragma once

#include <bitset>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace omni {

/// Thrown for malformed patterns. `position` is the byte index inside the
/// pattern, so the caller can turn it into a precise source location.
class RegexError : public std::runtime_error {
public:
    RegexError(std::size_t position, const std::string& message)
        : std::runtime_error(message), position(position)
    {
    }
    std::size_t position;
};

class Nfa {
public:
    using ByteSet = std::bitset<256>;

    struct State {
        // A state has at most one *byte edge*: on any byte in `bytes` we move
        // to `byte_target`. That is all Thompson's construction needs.
        bool has_byte_edge = false;
        ByteSet bytes;
        int byte_target = -1;
        // Any number of ε-edges.
        std::vector<int> epsilon;
        // >= 0 if reaching this state means "pattern number `accept` matched".
        int accept = -1;
    };

    /// Creates the automaton with only the common start state (state 0).
    Nfa();

    /// Adds a pattern. Throws RegexError if it is malformed.
    void add_regex(std::string_view pattern, int accept_id);
    /// Adds a fixed string, e.g. a keyword or operator like "while" or "<=".
    void add_literal(std::string_view literal, int accept_id);

    struct Match {
        std::size_t length;  // always > 0: empty matches are ignored
        int accept_id;
    };
    /// Finds the longest non-empty match starting at `position`.
    std::optional<Match> longest_match(std::string_view input, std::size_t position) const;

    std::size_t state_count() const { return states_.size(); }
    const State& state(int id) const { return states_[static_cast<std::size_t>(id)]; }

    /// All states reachable from `seeds` by ε-edges (including the seeds),
    /// sorted. This set is what a DFA state stands for (lexer/dfa.hpp).
    std::vector<int> epsilon_closure(const std::vector<int>& seeds) const;

private:
    class Builder;  // the regex parser that performs Thompson's construction (regex.cpp)

    int new_state();
    void add_epsilon_closure(int state, std::vector<int>& set, std::vector<std::size_t>& stamp,
                             std::size_t generation) const;

    std::vector<State> states_;
};

}  // namespace omni
