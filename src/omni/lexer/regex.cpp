#include "lexer/regex.hpp"

#include <algorithm>

namespace omni {

namespace {
/// A piece of automaton under construction: one entry and one exit state.
/// The exit state has no outgoing edges yet; gluing adds ε-edges to it.
struct Fragment {
    int entry;
    int exit;
};
}  // namespace

// ---------------------------------------------------------------------------
// The regex parser.
//
// It is a recursive-descent parser for this small grammar (lowest binding
// first). Each function returns the Fragment for what it parsed:
//
//     alternation   := concatenation ('|' concatenation)*
//     concatenation := repetition*
//     repetition    := atom ('*' | '+' | '?')*
//     atom          := '(' alternation ')' | '[' class ']' | '.' | '\' escape | byte
// ---------------------------------------------------------------------------
class Nfa::Builder {
public:
    Builder(Nfa& nfa, std::string_view pattern) : nfa_(nfa), pattern_(pattern) {}

    Fragment build()
    {
        Fragment fragment = alternation();
        if (!at_end()) {
            fail("unmatched ')'");  // the only way alternation() stops early
        }
        return fragment;
    }

private:
    Nfa& nfa_;
    std::string_view pattern_;
    std::size_t pos_ = 0;

    // --- small helpers ------------------------------------------------------

    bool at_end() const { return pos_ >= pattern_.size(); }
    char peek() const { return pattern_[pos_]; }

    [[noreturn]] void fail(const std::string& message) const { throw RegexError(pos_, message); }

    void epsilon(int from, int to) { nfa_.states_[static_cast<std::size_t>(from)].epsilon.push_back(to); }

    // --- the fragment constructors of Thompson's construction ---------------

    /// Matches the empty string: a single state that is entry and exit.
    Fragment empty()
    {
        int state = nfa_.new_state();
        return {state, state};
    }

    /// Matches one byte out of `bytes`.
    Fragment byte_set(const ByteSet& bytes)
    {
        int entry = nfa_.new_state();
        int exit = nfa_.new_state();
        State& state = nfa_.states_[static_cast<std::size_t>(entry)];
        state.has_byte_edge = true;
        state.bytes = bytes;
        state.byte_target = exit;
        return {entry, exit};
    }

    /// A then B.
    Fragment concat(Fragment a, Fragment b)
    {
        epsilon(a.exit, b.entry);
        return {a.entry, b.exit};
    }

    /// A or B.
    Fragment alternate(Fragment a, Fragment b)
    {
        int entry = nfa_.new_state();
        int exit = nfa_.new_state();
        epsilon(entry, a.entry);
        epsilon(entry, b.entry);
        epsilon(a.exit, exit);
        epsilon(b.exit, exit);
        return {entry, exit};
    }

    /// A zero or more times.
    Fragment star(Fragment a)
    {
        int entry = nfa_.new_state();
        int exit = nfa_.new_state();
        epsilon(entry, a.entry);  // go through A ...
        epsilon(entry, exit);     // ... or skip it entirely
        epsilon(a.exit, a.entry); // after A, repeat ...
        epsilon(a.exit, exit);    // ... or leave
        return {entry, exit};
    }

    /// A one or more times: like star, but without the skipping edge.
    Fragment plus(Fragment a)
    {
        int exit = nfa_.new_state();
        epsilon(a.exit, a.entry);
        epsilon(a.exit, exit);
        return {a.entry, exit};
    }

    /// A zero or one time.
    Fragment optional(Fragment a)
    {
        int entry = nfa_.new_state();
        int exit = nfa_.new_state();
        epsilon(entry, a.entry);
        epsilon(entry, exit);
        epsilon(a.exit, exit);
        return {entry, exit};
    }

    // --- the recursive-descent parser ---------------------------------------

    Fragment alternation()
    {
        Fragment result = concatenation();
        while (!at_end() && peek() == '|') {
            ++pos_;
            result = alternate(result, concatenation());
        }
        return result;
    }

    Fragment concatenation()
    {
        Fragment result = empty();
        while (!at_end() && peek() != '|' && peek() != ')') {
            result = concat(result, repetition());
        }
        return result;
    }

    Fragment repetition()
    {
        Fragment result = atom();
        while (!at_end()) {
            char c = peek();
            if (c == '*') {
                result = star(result);
            } else if (c == '+') {
                result = plus(result);
            } else if (c == '?') {
                result = optional(result);
            } else {
                break;
            }
            ++pos_;
        }
        return result;
    }

    Fragment atom()
    {
        char c = peek();
        switch (c) {
        case '(': {
            ++pos_;
            Fragment inner = alternation();
            if (at_end() || peek() != ')') {
                fail("missing ')'");
            }
            ++pos_;
            return inner;
        }
        case '[':
            ++pos_;
            return byte_set(character_class());
        case '.': {
            ++pos_;
            ByteSet any;
            any.set();
            any.reset('\n');
            return byte_set(any);
        }
        case '\\':
            ++pos_;
            return byte_set(escape());
        case '*':
        case '+':
        case '?':
            fail(std::string("'") + c + "' has nothing to repeat");
        default: {
            ++pos_;
            ByteSet single;
            single.set(static_cast<unsigned char>(c));
            return byte_set(single);
        }
        }
    }

    /// Parses what follows a backslash. Returns the set of bytes it stands for.
    ByteSet escape()
    {
        if (at_end()) {
            fail("pattern ends with a lone '\\'");
        }
        char c = pattern_[pos_++];
        ByteSet set;
        switch (c) {
        case 'd':
            for (char d = '0'; d <= '9'; ++d) set.set(static_cast<unsigned char>(d));
            break;
        case 'w':
            for (int b = 0; b < 256; ++b) {
                if ((b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') || b == '_') {
                    set.set(static_cast<std::size_t>(b));
                }
            }
            break;
        case 's':
            for (char w : {' ', '\t', '\n', '\r', '\f', '\v'}) set.set(static_cast<unsigned char>(w));
            break;
        case 'n': set.set('\n'); break;
        case 't': set.set('\t'); break;
        case 'r': set.set('\r'); break;
        case '0': set.set(0); break;
        default:  // \\ \/ \. \[ ... : the byte itself
            set.set(static_cast<unsigned char>(c));
            break;
        }
        return set;
    }

    /// Parses the inside of [...] (the '[' is already consumed).
    ByteSet character_class()
    {
        bool negated = false;
        if (!at_end() && peek() == '^') {
            negated = true;
            ++pos_;
        }
        ByteSet set;
        bool first = true;
        while (true) {
            if (at_end()) {
                fail("missing ']'");
            }
            char c = peek();
            if (c == ']' && !first) {
                ++pos_;
                break;
            }
            first = false;
            ++pos_;
            if (c == '\\') {
                ByteSet escaped = escape();
                // \d, \w, \s stand for several bytes: they cannot start a range.
                if (escaped.count() != 1) {
                    set |= escaped;
                    continue;
                }
                c = static_cast<char>(first_byte(escaped));
            }
            // A range like a-z (a '-' right before ']' is a literal '-').
            if (pos_ + 1 < pattern_.size() && peek() == '-' && pattern_[pos_ + 1] != ']') {
                ++pos_;
                char last = pattern_[pos_++];
                if (last == '\\') {
                    ByteSet escaped = escape();
                    if (escaped.count() != 1) {
                        fail("a range cannot end in a class like \\d");
                    }
                    last = static_cast<char>(first_byte(escaped));
                }
                auto lo = static_cast<unsigned char>(c);
                auto hi = static_cast<unsigned char>(last);
                if (lo > hi) {
                    fail("range is backwards");
                }
                for (unsigned b = lo; b <= hi; ++b) set.set(b);
            } else {
                set.set(static_cast<unsigned char>(c));
            }
        }
        return negated ? ~set : set;
    }

    static std::size_t first_byte(const ByteSet& set)
    {
        for (std::size_t b = 0; b < 256; ++b) {
            if (set.test(b)) return b;
        }
        return 0;
    }
};

// ---------------------------------------------------------------------------
// Nfa
// ---------------------------------------------------------------------------

Nfa::Nfa() { new_state(); }  // state 0: the common start state

int Nfa::new_state()
{
    states_.emplace_back();
    return static_cast<int>(states_.size()) - 1;
}

void Nfa::add_regex(std::string_view pattern, int accept_id)
{
    Fragment fragment = Builder(*this, pattern).build();
    states_[0].epsilon.push_back(fragment.entry);
    states_[static_cast<std::size_t>(fragment.exit)].accept = accept_id;
}

void Nfa::add_literal(std::string_view literal, int accept_id)
{
    int entry = new_state();
    int current = entry;
    for (char c : literal) {
        int next = new_state();
        State& state = states_[static_cast<std::size_t>(current)];
        state.has_byte_edge = true;
        state.bytes.set(static_cast<unsigned char>(c));
        state.byte_target = next;
        current = next;
    }
    states_[0].epsilon.push_back(entry);
    states_[static_cast<std::size_t>(current)].accept = accept_id;
}

/// Adds `state` and everything reachable from it through ε-edges to `set`.
/// `stamp[s] == generation` marks states already in the set, which avoids
/// both duplicates and endless loops on ε-cycles (they exist, e.g. in (a*)*).
void Nfa::add_epsilon_closure(int state, std::vector<int>& set, std::vector<std::size_t>& stamp,
                              std::size_t generation) const
{
    std::vector<int> todo{state};
    while (!todo.empty()) {
        int s = todo.back();
        todo.pop_back();
        if (stamp[static_cast<std::size_t>(s)] == generation) continue;
        stamp[static_cast<std::size_t>(s)] = generation;
        set.push_back(s);
        for (int next : states_[static_cast<std::size_t>(s)].epsilon) todo.push_back(next);
    }
}

std::vector<int> Nfa::epsilon_closure(const std::vector<int>& seeds) const
{
    std::vector<std::size_t> stamp(states_.size(), 0);
    std::vector<int> set;
    for (int seed : seeds) add_epsilon_closure(seed, set, stamp, 1);
    std::sort(set.begin(), set.end());
    return set;
}

std::optional<Nfa::Match> Nfa::longest_match(std::string_view input, std::size_t position) const
{
    std::vector<std::size_t> stamp(states_.size(), 0);
    std::size_t generation = 1;
    std::vector<int> current;
    std::vector<int> next;
    add_epsilon_closure(0, current, stamp, generation);

    std::optional<Match> best;
    for (std::size_t i = position; i < input.size() && !current.empty(); ++i) {
        auto byte = static_cast<unsigned char>(input[i]);

        // One simulation step: follow every byte edge that accepts `byte`.
        ++generation;
        next.clear();
        for (int s : current) {
            const State& state = states_[static_cast<std::size_t>(s)];
            if (state.has_byte_edge && state.bytes.test(byte)) {
                add_epsilon_closure(state.byte_target, next, stamp, generation);
            }
        }
        std::swap(current, next);

        // If any accepting state is reachable, the prefix up to here is a
        // match. Keep going: a longer match may follow (maximal munch).
        int winner = -1;
        for (int s : current) {
            int accept = states_[static_cast<std::size_t>(s)].accept;
            if (accept >= 0 && (winner < 0 || accept < winner)) winner = accept;
        }
        if (winner >= 0) {
            best = Match{i - position + 1, winner};
        }
    }
    return best;
}

}  // namespace omni
