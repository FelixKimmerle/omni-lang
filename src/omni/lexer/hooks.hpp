// =============================================================================
// lexer/hooks.hpp — token rules written in C++ instead of as regexes
// =============================================================================
//
// Regular expressions cannot count. That is a theorem (the pumping lemma for
// regular languages), not a missing feature of our regex engine. Some tokens
// need counting:
//
//   * Lua's long strings and comments, [==[ ... ]==], end with a bracket
//     that has *as many* '=' signs as the opening one. With n levels of '='
//     this is the language { [ =^n [ w ] =^n ] }, which is not regular for
//     the same reason { a^n b^n } is not.
//   * Nested comments, as in Haskell {- a {- b -} c -} or OCaml (* (* *) *),
//     must count how many are open.
//
// So, as for indentation (lexer.hpp), the library offers a few HOOKS:
// small C++ functions that a .lang file can use in place of a regex:
//
//     LONGSTRING        = @lua_long_bracket;
//     skip LONG_COMMENT = @lua_long_bracket("--");
//     skip COMMENT      = @nested("{-", "-}");
//
// A hook takes part in the longest-match competition like any other rule
// (lexer.hpp): at each position the lexer asks the DFA *and* every hook of
// the current mode, and the longest match wins; ties go to the rule listed
// first.
//
// A hook also decides the token's TEXT, the string the semantics see with
// @text(...). For a long string that is the content without the brackets,
// which is what a program means by it.
#pragma once

#include "support/source.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace omni {

/// What a hook matched: how many bytes, and the token's text.
struct HookMatch {
    std::size_t length = 0;  // > 0
    std::string text;
};

/// The signature of a hook: try to match at `position` in `file`. Returns
/// nothing if the hook does not apply here. Throws `Error` if the hook
/// applies but the input is wrong (an unfinished long string, say).
using LexerHookFunction = std::optional<HookMatch> (*)(const SourceFile& file, std::size_t position,
                                                       const std::vector<std::string>& arguments);

struct LexerHook {
    const char* name;
    std::size_t min_arguments;
    std::size_t max_arguments;
    LexerHookFunction function;
};

/// The hook called `name`, or nullptr.
const LexerHook* find_lexer_hook(std::string_view name);

/// "@lua_long_bracket, @nested" (for error messages).
std::string known_lexer_hooks();

}  // namespace omni
