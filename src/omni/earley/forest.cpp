#include "earley/forest.hpp"

namespace omni {

std::string describe_token(const Grammar& grammar, const Token& token)
{
    const std::string& kind = grammar.symbol(token.kind).name;
    // A literal token's kind already shows its text ("+"); a named one does not.
    if (!kind.empty() && kind.front() == '"') return kind;
    return kind + " '" + token.text + "'";
}

Error syntax_error(const Grammar& grammar, const std::vector<Token>& tokens, SourceLoc end_of_input, int position,
                   const std::set<std::string>& expected)
{
    std::string message;
    SourceLoc loc;
    if (position < static_cast<int>(tokens.size())) {
        const Token& token = tokens[static_cast<std::size_t>(position)];
        message = "unexpected " + describe_token(grammar, token);
        loc = token.loc;
    } else {
        message = "unexpected end of input";
        loc = end_of_input;
    }
    if (expected.empty()) {
        message += ", expected the end of the input";
    } else {
        message += ", expected ";
        if (expected.size() > 1) message += "one of: ";
        bool first = true;
        for (const std::string& name : expected) {
            message += (first ? "" : ", ") + name;
            first = false;
        }
    }
    return Error(loc, message);
}

}  // namespace omni
