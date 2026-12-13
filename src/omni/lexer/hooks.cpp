#include "lexer/hooks.hpp"

namespace omni {

namespace {

bool starts_with(std::string_view text, std::size_t position, std::string_view prefix)
{
    return text.substr(position, prefix.size()) == prefix;
}

/// Lua's long brackets (Lua 5.4 manual, section 3.1):
///
///     [[ text ]]    [=[ text ]=]    [==[ text ]==]    ...
///
/// The closing bracket needs exactly as many '=' as the opening one, so
/// "]]" may appear freely inside [=[ ... ]=]. A newline right after the
/// opening bracket is not part of the text. With an argument (a prefix,
/// "--" for comments), the bracket must follow that prefix.
std::optional<HookMatch> lua_long_bracket(const SourceFile& file, std::size_t position,
                                          const std::vector<std::string>& arguments)
{
    const std::string_view text = file.text();
    std::size_t p = position;
    if (!arguments.empty()) {
        if (!starts_with(text, p, arguments[0])) return std::nullopt;
        p += arguments[0].size();
    }
    // The opening bracket: '[', then level '=' signs, then '['.
    if (p >= text.size() || text[p] != '[') return std::nullopt;
    std::size_t level = 0;
    ++p;
    while (p < text.size() && text[p] == '=') ++level, ++p;
    if (p >= text.size() || text[p] != '[') return std::nullopt;  // "[=x" is no long bracket
    ++p;

    // Skip a first newline ("\r\n" counts as one).
    if (p < text.size() && text[p] == '\r') ++p;
    if (p < text.size() && text[p] == '\n') ++p;
    const std::size_t content = p;

    // Find "]" + level '=' + "]".
    const std::string closing = "]" + std::string(level, '=') + "]";
    const std::size_t end = text.find(closing, content);
    if (end == std::string_view::npos) {
        throw Error(SourceLoc{&file, position}, "this long bracket [" + std::string(level, '=') + "[ is never closed (expected " +
                                                    closing + ")");
    }
    return HookMatch{end + closing.size() - position, std::string(text.substr(content, end - content))};
}

/// @nested(open, close): a nested comment, as in Haskell's {- {- -} -}.
/// It counts how many are open, which no regex can do. The text is
/// everything between the outermost delimiters.
std::optional<HookMatch> nested(const SourceFile& file, std::size_t position, const std::vector<std::string>& arguments)
{
    const std::string_view text = file.text();
    const std::string& open = arguments[0];
    const std::string& close = arguments[1];
    if (!starts_with(text, position, open)) return std::nullopt;
    std::size_t depth = 1;
    std::size_t p = position + open.size();
    while (depth > 0) {
        if (p >= text.size()) throw Error(SourceLoc{&file, position}, "this " + open + " is never closed with " + close);
        if (starts_with(text, p, close)) {
            --depth;
            p += close.size();
        } else if (starts_with(text, p, open)) {
            ++depth;
            p += open.size();
        } else {
            ++p;
        }
    }
    const std::size_t inner = p - close.size();
    return HookMatch{p - position, std::string(text.substr(position + open.size(), inner - position - open.size()))};
}

const LexerHook kHooks[] = {
    {"lua_long_bracket", 0, 1, lua_long_bracket},
    {"nested", 2, 2, nested},
};

}  // namespace

const LexerHook* find_lexer_hook(std::string_view name)
{
    for (const LexerHook& hook : kHooks) {
        if (name == hook.name) return &hook;
    }
    return nullptr;
}

std::string known_lexer_hooks()
{
    std::string out = "@indentation";
    for (const LexerHook& hook : kHooks) out += std::string(", @") + hook.name;
    return out;
}

}  // namespace omni
