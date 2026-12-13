#include "lexer/lexer.hpp"

namespace omni {

Lexer::Lexer(std::vector<TokenRule> rules, std::vector<std::string> mode_names) : rules_(std::move(rules))
{
    std::vector<Nfa> nfas(mode_names.size());
    modes_.resize(mode_names.size());
    for (std::size_t m = 0; m < mode_names.size(); ++m) modes_[m].name = std::move(mode_names[m]);

    for (std::size_t i = 0; i < rules_.size(); ++i) {
        const TokenRule& rule = rules_[i];
        const auto mode = static_cast<std::size_t>(rule.mode);
        if (rule.hook) {  // hooks are not part of the automaton: match() calls them
            modes_[mode].hooks.push_back(i);
            continue;
        }
        int accept_id = static_cast<int>(i);  // lower index = higher priority
        if (rule.is_literal) {
            nfas[mode].add_literal(rule.pattern, accept_id);
            continue;
        }
        try {
            nfas[mode].add_regex(rule.pattern, accept_id);
        } catch (const RegexError& error) {
            // defined_at points at the opening '/', the pattern starts one later.
            SourceLoc loc = rule.defined_at;
            if (loc.valid()) loc.offset += 1 + error.position;
            throw Error(loc, "invalid regular expression for token " + rule.name + ": " + error.what());
        }
    }
    for (std::size_t m = 0; m < modes_.size(); ++m) modes_[m].dfa = LazyDfa(std::move(nfas[m]));
}

Lexer::Lexeme Lexer::match(const SourceFile& file, std::size_t pos, int mode_id) const
{
    const std::string& text = file.text();
    const Mode& mode = modes_[static_cast<std::size_t>(mode_id)];

    // The automaton gives the best regex or literal rule...
    std::optional<Lexeme> best;
    if (auto found = mode.dfa.longest_match(text, pos)) {
        best = Lexeme{&rules_[static_cast<std::size_t>(found->accept_id)], found->length, std::nullopt};
    }
    // ...and each hook competes with it: longer wins, then the earlier rule.
    for (std::size_t index : mode.hooks) {
        const TokenRule& rule = rules_[index];
        std::optional<HookMatch> found = rule.hook->function(file, pos, rule.hook_arguments);
        if (!found) continue;
        if (!best || found->length > best->length || (found->length == best->length && &rule < best->rule)) {
            best = Lexeme{&rule, found->length, std::move(found->text)};
        }
    }
    if (!best) {
        unsigned char c = static_cast<unsigned char>(text[pos]);
        std::string shown = (c >= 32 && c < 127) ? std::string("'") + text[pos] + "'"
                                                  : "byte " + std::to_string(static_cast<int>(c));
        std::string where = mode_id == 0 ? "" : " in mode '" + mode.name + "'";
        throw Error(SourceLoc{&file, pos}, "no token rule matches " + shown + where);
    }
    return std::move(*best);
}

void Lexer::change_mode(const TokenRule& rule, ModeStack& modes, const SourceFile& file, std::size_t pos) const
{
    switch (rule.action) {
    case TokenRule::Action::None:
        return;
    case TokenRule::Action::Switch:
        modes.entries.back().first = rule.target_mode;
        return;
    case TokenRule::Action::Push:
        modes.entries.emplace_back(rule.target_mode, pos);
        return;
    case TokenRule::Action::Pop:
        if (modes.entries.size() == 1) {
            throw Error(SourceLoc{&file, pos}, "unbalanced " + rule.name + ": it ends a mode that was never entered");
        }
        modes.entries.pop_back();
        return;
    }
}

void Lexer::check_finished(const ModeStack& modes, const SourceFile& file) const
{
    if (modes.entries.size() == 1 && modes.current() == 0) return;
    const auto& [mode, entered] = modes.entries.back();
    throw Error(SourceLoc{&file, entered}, "the file ends in mode '" + modes_[static_cast<std::size_t>(mode)].name +
                                               "', which starts here and is never left (an unfinished string or comment?)");
}

std::vector<Token> Lexer::tokenize(const SourceFile& file) const
{
    if (indentation_) return tokenize_with_indentation(file);
    const std::string& text = file.text();
    std::vector<Token> tokens;
    ModeStack modes;
    std::size_t pos = 0;
    while (pos < text.size()) {
        Lexeme lexeme = match(file, pos, modes.current());
        const TokenRule& rule = *lexeme.rule;
        if (!rule.skip) tokens.push_back(Token{rule.terminal, lexeme.text(text, pos), SourceLoc{&file, pos}});
        change_mode(rule, modes, file, pos);
        pos += lexeme.length;
    }
    check_finished(modes, file);
    return tokens;
}

std::vector<Token> Lexer::tokenize_with_indentation(const SourceFile& file) const
{
    const std::string& text = file.text();
    const IndentationTokens& layout = *indentation_;
    std::vector<Token> tokens;
    std::vector<int> levels{0};  // the open indentation levels (columns)
    int brackets = 0;            // how many (, [ and { are open
    bool line_start = true;
    ModeStack modes;
    std::size_t pos = 0;

    auto emit = [&](SymbolId kind, std::size_t at) { tokens.push_back(Token{kind, "", SourceLoc{&file, at}}); };

    while (pos < text.size()) {
        // The layout only counts in code (the default mode), not inside a
        // string or comment of another mode.
        const bool in_code = modes.current() == 0;
        if (line_start && brackets == 0 && in_code) {
            // Measure the indentation: a space counts 1, a tab moves to the
            // next multiple of 8 (Python's rule).
            int column = 0;
            std::size_t p = pos;
            for (; p < text.size() && (text[p] == ' ' || text[p] == '\t'); ++p) {
                column = text[p] == '\t' ? (column / 8 + 1) * 8 : column + 1;
            }
            // Skip whatever the skip rules match (comments). If nothing but
            // the end of the line follows, the line is blank: ignore it.
            std::size_t q = p;
            while (q < text.size() && text[q] != '\n' && text[q] != '\r') {
                Lexeme lexeme = match(file, q, 0);
                if (!lexeme.rule->skip || lexeme.rule->action != TokenRule::Action::None) break;
                q += lexeme.length;
            }
            if (q >= text.size()) break;
            if (text[q] == '\n' || text[q] == '\r') {
                pos = q + 1;
                continue;
            }
            // A line with content: compare its indentation with the open levels.
            if (column > levels.back()) {
                levels.push_back(column);
                emit(layout.indent, p);
            }
            while (column < levels.back()) {
                levels.pop_back();
                emit(layout.dedent, p);
                if (column > levels.back()) {
                    throw Error(SourceLoc{&file, p}, "this line's indentation matches no enclosing block");
                }
            }
            line_start = false;
            pos = p;
            continue;
        }
        if (text[pos] == '\n' && in_code) {
            if (brackets == 0) {  // the end of a logical line (inside brackets, just a space)
                emit(layout.newline, pos);
                line_start = true;
            }
            ++pos;
            continue;
        }
        Lexeme lexeme = match(file, pos, modes.current());
        const TokenRule& rule = *lexeme.rule;
        if (!rule.skip) {
            const std::size_t length = lexeme.length;
            if (rule.is_literal && length == 1 && (text[pos] == '(' || text[pos] == '[' || text[pos] == '{')) ++brackets;
            if (rule.is_literal && length == 1 && (text[pos] == ')' || text[pos] == ']' || text[pos] == '}') && brackets > 0) {
                --brackets;
            }
            tokens.push_back(Token{rule.terminal, lexeme.text(text, pos), SourceLoc{&file, pos}});
        }
        change_mode(rule, modes, file, pos);
        pos += lexeme.length;
    }
    check_finished(modes, file);
    // At the end: finish the last line and close every open block.
    if (!tokens.empty() && tokens.back().kind != layout.newline && tokens.back().kind != layout.dedent) {
        emit(layout.newline, text.size());
    }
    for (std::size_t i = 1; i < levels.size(); ++i) emit(layout.dedent, text.size());
    return tokens;
}

}  // namespace omni
