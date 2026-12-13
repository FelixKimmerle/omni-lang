// The loader for .lang files: a recursive-descent parser over MetaLexer
// tokens, followed by consistency checks. The meta grammar:
//
//     file      := 'language' NAME ';' tokens? grammar (typing | semantics)* ['%%' program]
//     tokens    := 'tokens' '{' (token_rule | mode)* '}'
//     mode      := 'mode' NAME '{' token_rule* '}'
//     token_rule:= ['skip'] NAME '=' pattern [action] ';'
//                | STRING [action] ';'                       (a literal of the grammar)
//                | '@' 'indentation' '(' NAME ',' NAME ',' NAME ')' ';'
//     pattern   := REGEX | STRING | '@' NAME ['(' STRING (',' STRING)* ')']
//     action    := '->' ('pop' | 'push' '(' NAME ')' | NAME)
//     grammar   := 'grammar' '{' rule* '}'
//     rule      := NAME '::=' alternative ('|' alternative)* ';'
//     alternative := element* ['=>' NAME] annotation*
//     element   := [NAME ':'] (NAME | STRING) ['*' | '+' | '?']
//     annotation:= ('%left' | '%right' | '%nonassoc' | '%prec') INTEGER
//     semantics := 'semantics' '{' action* '}'
//     action    := NAME '=>' expr ';'  |  NAME block
//     typing    := 'typing' '{' (NAME ':' clause (',' clause)* ';')* '}'
//                  (clauses and terms: see typing/typing_rules.hpp)
#include "langfile/language.hpp"

#include "langfile/meta_lexer.hpp"
#include "langfile/template_parser.hpp"

#include <map>
#include <optional>
#include <tuple>

namespace omni {

namespace {

/// Finds a line consisting only of "%%". Returns the offset of its first
/// character, or npos.
std::size_t find_program_separator(const std::string& text)
{
    std::size_t line_start = 0;
    while (line_start < text.size()) {
        std::size_t line_end = text.find('\n', line_start);
        if (line_end == std::string::npos) line_end = text.size();
        std::string_view line(text.data() + line_start, line_end - line_start);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
        if (line == "%%") return line_start;
        line_start = line_end + 1;
    }
    return std::string::npos;
}

class LanguageLoader {
public:
    LanguageLoader(std::shared_ptr<const SourceFile> file, std::size_t end)
        : language_(std::make_unique<Language>()), lexer_(*file, end)
    {
        language_->file = std::move(file);
    }

    std::unique_ptr<Language> load()
    {
        lexer_.expect("language", "at the start of the file");
        language_->name = lexer_.expect_identifier("after 'language'").text;
        lexer_.expect(";", "after the language name");

        bool seen_tokens = false;
        bool seen_grammar = false;
        while (lexer_.peek().kind != MetaToken::Kind::End) {
            MetaToken section = lexer_.expect_identifier("(a section: tokens, grammar, typing or semantics)");
            if (section.text == "tokens") {
                if (seen_tokens) lexer_.fail(section, "there can only be one tokens section");
                if (seen_grammar) lexer_.fail(section, "the tokens section must come before the grammar");
                seen_tokens = true;
                parse_tokens_section();
            } else if (section.text == "grammar") {
                if (seen_grammar) lexer_.fail(section, "there can only be one grammar section");
                seen_grammar = true;
                parse_grammar_section(section);
            } else if (section.text == "semantics") {
                if (!seen_grammar) lexer_.fail(section, "the semantics section must come after the grammar");
                if (language_->has_semantics) lexer_.fail(section, "there can only be one semantics section");
                language_->has_semantics = true;
                parse_semantics_section();
            } else if (section.text == "typing") {
                if (!seen_grammar) lexer_.fail(section, "the typing section must come after the grammar");
                if (language_->has_typing) lexer_.fail(section, "there can only be one typing section");
                language_->has_typing = true;
                parse_typing_section();
            } else {
                lexer_.fail(section, "unknown section '" + section.text +
                                         "' (expected tokens, grammar, typing or semantics)");
            }
        }
        if (!seen_grammar) lexer_.fail(lexer_.peek(), "the file has no grammar section");
        if (language_->has_semantics) check_semantics();
        if (language_->has_typing) check_typing();
        return std::move(language_);
    }

private:
    std::unique_ptr<Language> language_;
    MetaLexer lexer_;
    std::vector<TokenRule> named_tokens_;      // from the tokens section, in order
    std::vector<TokenRule> literal_tokens_;    // from string literals (grammar, or tokens section)
    std::vector<TokenRule> layout_tokens_;     // produced by the indentation hook, not by a regex
    std::vector<std::string> modes_{"default"};  // lexer modes (see lexer/lexer.hpp); 0 is default
    /// Mode names used in `-> push(NAME)` or `-> NAME`, resolved at the end
    /// of the tokens section (a mode may be used before its block).
    struct ModeReference {
        bool literal;       // in literal_tokens_ or named_tokens_
        std::size_t index;  // the rule's position there
        MetaToken name;
    };
    std::vector<ModeReference> mode_references_;
    std::optional<IndentationTokens> indentation_;
    std::map<std::string, RuleId> labels_;

    Grammar& grammar() { return language_->grammar; }

    // -- tokens { ... } -------------------------------------------------------

    void parse_tokens_section()
    {
        lexer_.expect("{", "after 'tokens'");
        parse_token_rules(0);
        for (const ModeReference& reference : mode_references_) {
            int target = mode_id(reference.name.text);
            if (target < 0) lexer_.fail(reference.name, "unknown lexer mode '" + reference.name.text + "'");
            (reference.literal ? literal_tokens_ : named_tokens_)[reference.index].target_mode = target;
        }
    }

    int mode_id(const std::string& name) const
    {
        for (std::size_t i = 0; i < modes_.size(); ++i) {
            if (modes_[i] == name) return static_cast<int>(i);
        }
        return -1;
    }

    /// The rules of one mode, up to and including the closing '}'.
    void parse_token_rules(int mode)
    {
        while (!lexer_.accept("}")) {
            if (lexer_.check("@")) {
                if (mode != 0) lexer_.fail(lexer_.peek(), "@indentation belongs in the tokens section itself, not in a mode");
                parse_indentation_hook();
                continue;
            }
            if (lexer_.accept("mode")) {
                MetaToken name = lexer_.expect_identifier("(the name of the mode)");
                if (mode != 0) lexer_.fail(name, "modes cannot be nested; declare mode " + name.text + " on its own");
                if (mode_id(name.text) >= 0) lexer_.fail(name, "the mode '" + name.text + "' is defined twice");
                if (name.text == "push" || name.text == "pop") lexer_.fail(name, "'" + name.text + "' cannot be a mode name");
                modes_.push_back(name.text);
                lexer_.expect("{", "after the mode name");
                parse_token_rules(static_cast<int>(modes_.size()) - 1);
                continue;
            }
            if (lexer_.peek().kind == MetaToken::Kind::String) {
                parse_literal_rule(mode);
                continue;
            }
            parse_named_rule(mode);
        }
    }

    /// "}" -> pop;   A literal of the grammar with a mode action.
    void parse_literal_rule(int mode)
    {
        MetaToken token = lexer_.next();
        if (token.text.empty()) lexer_.fail(token, "a literal cannot be empty");
        TokenRule rule;
        rule.name = "\"" + token.text + "\"";
        rule.pattern = token.text;
        rule.is_literal = true;
        rule.mode = mode;
        rule.defined_at = token.loc;
        for (const TokenRule& other : literal_tokens_) {
            if (other.name == rule.name && other.mode == mode) lexer_.fail(token, rule.name + " is listed twice in this mode");
        }
        auto existing = grammar().find(rule.name);
        rule.terminal = existing ? *existing : grammar().add_terminal(rule.name, token.loc);
        parse_mode_action(rule, true, literal_tokens_.size());
        lexer_.expect(";", "after the literal");
        literal_tokens_.push_back(std::move(rule));
    }

    /// [skip] NAME = pattern [action];
    void parse_named_rule(int mode)
    {
        bool skip = lexer_.accept("skip");
        MetaToken name = lexer_.expect_identifier("(the token name)");
        lexer_.expect("=", "after the token name");

        TokenRule rule;
        rule.name = name.text;
        rule.skip = skip;
        rule.mode = mode;
        if (lexer_.at_regex()) {
            std::tie(rule.pattern, rule.defined_at) = lexer_.read_regex();
        } else {
            MetaToken pattern = lexer_.next();
            rule.defined_at = pattern.loc;
            if (pattern.kind == MetaToken::Kind::String) {
                if (pattern.text.empty()) lexer_.fail(pattern, "a literal cannot be empty");
                rule.pattern = pattern.text;
                rule.is_literal = true;
            } else if (pattern.kind == MetaToken::Kind::Punct && pattern.text == "@") {
                parse_hook_pattern(rule);
            } else {
                lexer_.fail(pattern, "expected a regular expression /.../, a \"literal\" or a @hook, found " + describe(pattern));
            }
        }
        parse_mode_action(rule, false, named_tokens_.size());
        lexer_.expect(";", "after the token's pattern");

        // The same name may be used in several modes: it is the same token.
        for (const TokenRule& other : named_tokens_) {
            if (other.name != name.text) continue;
            if (other.mode == mode) lexer_.fail(name, "token " + name.text + " is defined twice");
            if (other.skip != skip) lexer_.fail(name, "token " + name.text + " is a skip token in one mode but not in another");
            rule.terminal = other.terminal;
        }
        if (!skip && rule.terminal < 0) rule.terminal = grammar().add_terminal(name.text, name.loc);
        named_tokens_.push_back(std::move(rule));
    }

    /// After the '@' of a pattern: NAME ['(' STRING (',' STRING)* ')'] (lexer/hooks.hpp).
    void parse_hook_pattern(TokenRule& rule)
    {
        MetaToken name = lexer_.expect_identifier("(the name of a lexer hook) after '@'");
        if (name.text == "indentation") {
            lexer_.fail(name, "@indentation is not a pattern; write it on its own: @indentation(NEWLINE, INDENT, DEDENT);");
        }
        rule.hook = find_lexer_hook(name.text);
        if (!rule.hook) lexer_.fail(name, "unknown lexer hook @" + name.text + " (known: " + known_lexer_hooks() + ")");
        if (lexer_.accept("(")) {
            do {
                MetaToken argument = lexer_.next();
                if (argument.kind != MetaToken::Kind::String) lexer_.fail(argument, "a hook's arguments are \"literals\"");
                rule.hook_arguments.push_back(argument.text);
            } while (lexer_.accept(","));
            lexer_.expect(")", "after the hook's arguments");
        }
        const std::size_t count = rule.hook_arguments.size();
        if (count < rule.hook->min_arguments || count > rule.hook->max_arguments) {
            std::string expected = rule.hook->min_arguments == rule.hook->max_arguments
                                       ? std::to_string(rule.hook->min_arguments)
                                       : std::to_string(rule.hook->min_arguments) + " to " + std::to_string(rule.hook->max_arguments);
            lexer_.fail(name, "@" + name.text + " takes " + expected + " argument(s), not " + std::to_string(count));
        }
    }

    /// ['->' ('pop' | 'push' '(' NAME ')' | NAME)]
    void parse_mode_action(TokenRule& rule, bool literal, std::size_t index)
    {
        if (!lexer_.accept("->")) return;
        if (lexer_.accept("pop")) {
            rule.action = TokenRule::Action::Pop;
            return;
        }
        if (lexer_.accept("push")) {
            lexer_.expect("(", "after push");
            rule.action = TokenRule::Action::Push;
            mode_references_.push_back({literal, index, lexer_.expect_identifier("(the mode to enter)")});
            lexer_.expect(")", "after the mode name");
            return;
        }
        rule.action = TokenRule::Action::Switch;
        mode_references_.push_back({literal, index, lexer_.expect_identifier("(a mode name, push(NAME) or pop) after '->'")});
    }

    /// @indentation(NEWLINE, INDENT, DEDENT); (see lexer/lexer.hpp). The
    /// three names become terminals that no regex produces: only the hook does.
    void parse_indentation_hook()
    {
        MetaToken at = lexer_.next();
        MetaToken which = lexer_.expect_identifier("after '@'");
        if (which.text != "indentation") {
            lexer_.fail(which, "@" + which.text + " is a token pattern: write NAME = @" + which.text + "; (on its own, only @indentation)");
        }
        if (indentation_) lexer_.fail(at, "@indentation is given twice");
        lexer_.expect("(", "after @indentation");
        SymbolId names[3];
        const char* roles[3] = {"(the NEWLINE token)", "(the INDENT token)", "(the DEDENT token)"};
        for (int i = 0; i < 3; ++i) {
            if (i) lexer_.expect(",", "between the token names");
            MetaToken name = lexer_.expect_identifier(roles[i]);
            if (grammar().find(name.text)) lexer_.fail(name, "token " + name.text + " is defined twice");
            names[i] = grammar().add_terminal(name.text, name.loc);
            TokenRule placeholder;  // reserves the name; never matched (see parse_grammar_section)
            placeholder.name = name.text;
            placeholder.terminal = names[i];
            placeholder.defined_at = name.loc;
            layout_tokens_.push_back(std::move(placeholder));
        }
        lexer_.expect(")", "after the token names");
        lexer_.expect(";", "after @indentation(...)");
        indentation_ = IndentationTokens{names[0], names[1], names[2]};
    }

    // -- grammar { ... } ------------------------------------------------------

    void parse_grammar_section(const MetaToken& section)
    {
        lexer_.expect("{", "after 'grammar'");
        SymbolId start = -1;
        while (!lexer_.accept("}")) {
            MetaToken lhs_name = lexer_.expect_identifier("(the left side of a rule)");
            for (const auto* list : {&named_tokens_, &layout_tokens_}) {
                for (const TokenRule& token : *list) {
                    if (token.name == lhs_name.text) lexer_.fail(lhs_name, "'" + lhs_name.text + "' is a token, not a rule");
                }
            }
            SymbolId lhs = grammar().nonterminal(lhs_name.text, lhs_name.loc);
            if (start < 0) start = lhs;  // the first rule defines the start symbol
            lexer_.expect("::=", "after the rule name");
            do {
                parse_alternative(lhs);
            } while (lexer_.accept("|"));
            lexer_.expect(";", "at the end of the rule");
        }
        if (start < 0) lexer_.fail(section, "the grammar has no rules");
        grammar().finalize(start);

        // Literals first, so that keywords beat identifiers of equal length.
        std::vector<TokenRule> all = literal_tokens_;
        all.insert(all.end(), named_tokens_.begin(), named_tokens_.end());
        language_->lexer = Lexer(std::move(all), modes_);
        if (indentation_) language_->lexer.set_indentation(*indentation_);
    }

    void parse_alternative(SymbolId lhs)
    {
        Rule rule;
        rule.lhs = lhs;
        rule.loc = lexer_.peek().loc;

        // Elements until a token that ends the alternative.
        while (!lexer_.check("|") && !lexer_.check(";") && !lexer_.check("=>") && !lexer_.check("%")) {
            std::string child_name;
            SymbolId symbol = parse_element(child_name);
            rule.rhs.push_back(symbol);
            rule.child_names.push_back(child_name);
        }
        for (std::size_t i = 0; i < rule.child_names.size(); ++i) {
            for (std::size_t j = 0; j < i; ++j) {
                if (!rule.child_names[i].empty() && rule.child_names[i] == rule.child_names[j]) {
                    throw Error(rule.loc, "two children are called '" + rule.child_names[i] + "'");
                }
            }
        }

        if (lexer_.accept("=>")) {
            MetaToken label = lexer_.expect_identifier("(the label of the alternative)");
            if (labels_.count(label.text)) lexer_.fail(label, "the label '" + label.text + "' is used twice");
            rule.label = label.text;
            labels_[label.text] = static_cast<RuleId>(grammar().rules().size());  // the id add_rule will assign
        }
        while (lexer_.accept("%")) {
            MetaToken kind = lexer_.expect_identifier("after '%'");
            if (kind.text == "left") rule.assoc = Assoc::Left;
            else if (kind.text == "right") rule.assoc = Assoc::Right;
            else if (kind.text == "nonassoc") rule.assoc = Assoc::NonAssoc;
            else if (kind.text == "prec") rule.assoc = Assoc::None;
            else lexer_.fail(kind, "unknown annotation %" + kind.text + " (known: %left %right %nonassoc %prec)");
            rule.precedence = std::stoi(lexer_.expect_integer("(the precedence level)").text);
        }
        grammar().add_rule(std::move(rule));
    }

    SymbolId parse_element(std::string& child_name)
    {
        MetaToken token = lexer_.next();
        if (token.kind == MetaToken::Kind::Identifier && lexer_.accept(":")) {
            child_name = token.text;
            token = lexer_.next();
        }
        if (token.kind == MetaToken::Kind::Punct && token.text == "{") return separated_list(token);
        SymbolId symbol = -1;
        if (token.kind == MetaToken::Kind::String) {
            symbol = literal_terminal(token);
        } else if (token.kind == MetaToken::Kind::Identifier) {
            symbol = named_symbol(token);
        } else {
            lexer_.fail(token, "expected a grammar symbol (a name or a \"literal\"), found " + describe(token));
        }
        if (lexer_.accept("*")) return grammar().list_of(symbol, ListKind::Star, token.loc);
        if (lexer_.accept("+")) return grammar().list_of(symbol, ListKind::Plus, token.loc);
        if (lexer_.accept("?")) return grammar().list_of(symbol, ListKind::Optional, token.loc);
        return symbol;
    }

    /// {X sep}* or {X sep}+, after the '{'.
    SymbolId separated_list(const MetaToken& open)
    {
        std::string ignored;
        SymbolId element = parse_element(ignored);
        if (!ignored.empty()) lexer_.fail(open, "list elements cannot be named; name the whole list instead");
        MetaToken separator_token = lexer_.next();
        if (separator_token.kind != MetaToken::Kind::String) {
            lexer_.fail(separator_token, "expected the separator, a \"literal\", as in {Expr \",\"}*");
        }
        SymbolId separator = literal_terminal(separator_token);
        lexer_.expect("}", "after the separator");
        if (lexer_.accept("*")) return grammar().list_of(element, ListKind::Star, open.loc, separator);
        if (lexer_.accept("+")) return grammar().list_of(element, ListKind::Plus, open.loc, separator);
        lexer_.fail(lexer_.peek(), "expected * or + after a separated list {X \"sep\"}");
    }

    SymbolId literal_terminal(const MetaToken& token)
    {
        if (token.text.empty()) lexer_.fail(token, "a literal cannot be empty");
        std::string name = "\"" + token.text + "\"";
        if (auto existing = grammar().find(name)) {
            // Declared in the tokens section, maybe for another mode only:
            // every literal of the grammar is a token of the default mode.
            for (const TokenRule& rule : literal_tokens_) {
                if (rule.name == name && rule.mode == 0) return *existing;
            }
            TokenRule rule;
            rule.name = name;
            rule.pattern = token.text;
            rule.is_literal = true;
            rule.terminal = *existing;
            rule.defined_at = token.loc;
            literal_tokens_.push_back(std::move(rule));
            return *existing;
        }
        SymbolId terminal = grammar().add_terminal(name, token.loc);
        TokenRule rule;
        rule.name = name;
        rule.pattern = token.text;
        rule.is_literal = true;
        rule.terminal = terminal;
        rule.defined_at = token.loc;
        literal_tokens_.push_back(std::move(rule));
        return terminal;
    }

    SymbolId named_symbol(const MetaToken& token)
    {
        for (const TokenRule& rule : named_tokens_) {
            if (rule.name == token.text) {
                if (rule.skip) lexer_.fail(token, "'" + token.text + "' is a skip token, it never reaches the parser");
                return rule.terminal;
            }
        }
        for (const TokenRule& rule : layout_tokens_) {
            if (rule.name == token.text) return rule.terminal;
        }
        return grammar().nonterminal(token.text, token.loc);
    }

    // -- semantics { ... } ----------------------------------------------------

    void parse_semantics_section()
    {
        lexer_.expect("{", "after 'semantics'");
        TemplateParser templates(lexer_);
        while (!lexer_.accept("}")) {
            MetaToken label = lexer_.expect_identifier("(the label of a grammar alternative)");
            auto rule = labels_.find(label.text);
            if (rule == labels_.end()) lexer_.fail(label, "no grammar alternative is labelled '" + label.text + "'");
            if (language_->actions.count(rule->second)) lexer_.fail(label, "'" + label.text + "' has two actions");

            SemanticAction action;
            action.loc = label.loc;
            if (lexer_.accept("=>")) {
                action.kind = SemanticAction::Kind::Expression;
                action.expression = templates.expression();
                lexer_.expect(";", "after the expression action");
            } else if (lexer_.check("{")) {
                action.kind = SemanticAction::Kind::Statements;
                action.statements = templates.block();
            } else {
                lexer_.fail(lexer_.peek(), "expected '=> expression;' or '{ statements }' after the label");
            }
            language_->actions.emplace(rule->second, std::move(action));
        }
    }

    // -- typing { ... } -------------------------------------------------------

    void parse_typing_section()
    {
        lexer_.expect("{", "after 'typing'");
        while (!lexer_.accept("}")) {
            MetaToken label = lexer_.expect_identifier("(the label of a grammar alternative)");
            auto rule = labels_.find(label.text);
            if (rule == labels_.end()) lexer_.fail(label, "no grammar alternative is labelled '" + label.text + "'");
            if (language_->typing.count(rule->second)) lexer_.fail(label, "'" + label.text + "' has two typing rules");
            lexer_.expect(":", "after the label (label : clause, clause, ...;)");
            TypingAction action;
            action.loc = label.loc;
            if (!lexer_.check(";")) {
                do {
                    action.clauses.push_back(type_clause());
                } while (lexer_.accept(","));
            }
            lexer_.expect(";", "after the typing clauses");
            language_->typing.emplace(rule->second, std::move(action));
        }
    }

    TypeClause type_clause()
    {
        TypeClause clause;
        clause.loc = lexer_.peek().loc;
        if (lexer_.accept("before")) {
            clause = type_clause();
            if (clause.kind == TypeClause::Kind::Scope) lexer_.fail(lexer_.peek(), "'before scope' makes no sense; write 'scope'");
            clause.before = true;
            return clause;
        }
        if (lexer_.accept("scope")) {
            clause.kind = TypeClause::Kind::Scope;
            return clause;
        }
        if (lexer_.accept("declare")) {
            clause.kind = TypeClause::Kind::Declare;
            lexer_.expect("(", "after 'declare'");
            if (lexer_.check("$") || lexer_.check("^") || lexer_.check("?")) {  // declare(^owner.name, T): a field
                TypeTerm field = type_term();
                if (field.kind != TypeTerm::Kind::Field) {
                    lexer_.fail(lexer_.peek(), "expected a field (declare(^owner.name, type)) or a name");
                }
                clause.field = true;
                clause.name = field.name;
                clause.literal = field.literal;
                clause.left = std::move(field.arguments[0]);
            } else {
                std::tie(clause.name, clause.literal) = declared_name();
                clause.space = name_space();
            }
            lexer_.expect(",", "after the name (declare(name, type))");
            clause.right = type_term();
            lexer_.expect(")", "after the type");
            return clause;
        }
        if (lexer_.check("^")) {  // ^name := term   or   ^name = term (a unification)
            TypeTerm left = type_term();
            if (lexer_.accept(":=")) {
                clause.kind = TypeClause::Kind::Set;
                clause.name = left.name;
                clause.right = type_term();
                return clause;
            }
            clause.left = std::move(left);
        } else {
            clause.left = type_term();
        }
        lexer_.expect("=", "between the two types (found = expected)");
        clause.kind = TypeClause::Kind::Unify;
        clause.right = type_term();
        return clause;
    }

    /// ['in' NAME]: the namespace of a declared name.
    std::string name_space()
    {
        if (!lexer_.accept("in")) return "";
        return lexer_.expect_identifier("after 'in' (a namespace, such as `type`)").text;
    }

    /// A token child or a "literal" (for declare and lookup).
    std::pair<std::string, bool> declared_name()
    {
        MetaToken name = lexer_.next();
        if (name.kind == MetaToken::Kind::String) return {name.text, true};
        if (name.kind != MetaToken::Kind::Identifier) {
            lexer_.fail(name, "expected a token child or a \"literal\", found " + describe(name));
        }
        return {name.text, false};
    }

    /// A term, followed by any number of `.field`.
    TypeTerm type_term()
    {
        TypeTerm term = simple_type_term();
        while (lexer_.accept(".")) {
            TypeTerm field;
            field.kind = TypeTerm::Kind::Field;
            field.loc = term.loc;
            std::tie(field.name, field.literal) = declared_name();
            field.arguments.push_back(std::move(term));
            term = std::move(field);
        }
        return term;
    }

    TypeTerm simple_type_term()
    {
        MetaToken token = lexer_.next();
        TypeTerm term;
        term.loc = token.loc;
        if (token.kind == MetaToken::Kind::Punct && token.text == "$") {
            if (lexer_.accept("$")) {
                term.kind = TypeTerm::Kind::Self;
            } else {
                term.kind = TypeTerm::Kind::Child;
                term.name = lexer_.expect_identifier("after '$' (a child name, or $$ for this node)").text;
            }
            return term;
        }
        if (token.kind == MetaToken::Kind::Punct && (token.text == "?" || token.text == "^")) {
            term.kind = token.text == "?" ? TypeTerm::Kind::Fresh : TypeTerm::Kind::Inherited;
            term.name = lexer_.expect_identifier("after '" + token.text + "'").text;
            return term;
        }
        if (token.kind != MetaToken::Kind::Identifier) {
            lexer_.fail(token, "expected a type ($$, $child, ?var, ^attr, lookup(name) or a constructor), found " +
                                   describe(token));
        }
        if (token.text == "lookup") {
            term.kind = TypeTerm::Kind::Lookup;
            lexer_.expect("(", "after 'lookup'");
            std::tie(term.name, term.literal) = declared_name();
            term.space = name_space();
            lexer_.expect(")", "after the name");
            return term;
        }
        if (token.text == "type" && lexer_.accept("(")) {
            term.kind = TypeTerm::Kind::Named;
            std::tie(term.name, term.literal) = declared_name();
            lexer_.expect(")", "after the name");
            return term;
        }
        term.kind = TypeTerm::Kind::Constructor;
        term.name = token.text;
        if (lexer_.accept("(") && !lexer_.accept(")")) {
            do {
                term.arguments.push_back(type_term());
            } while (lexer_.accept(","));
            lexer_.expect(")", "after the type arguments");
        }
        if (lexer_.accept("->")) {
            term.arrow = true;
            term.arguments.push_back(type_term());
        }
        return term;
    }

    // -- consistency checks -----------------------------------------------------
    //
    // Everything that can be checked without a program is checked here, so
    // mistakes in a .lang file are reported once, at load time, with a
    // location in the .lang file.

    void check_semantics()
    {
        const Grammar& g = grammar();
        for (const Rule& rule : g.rules()) {
            if (rule.id == g.start_rule() || g.symbol(rule.lhs).list_kind != ListKind::None) continue;
            if (rule.label.empty()) {
                int nonterminals = 0;
                for (SymbolId s : rule.rhs) nonterminals += g.is_terminal(s) ? 0 : 1;
                if (nonterminals != 1) {
                    throw Error(rule.loc, "the alternative '" + g.rule_to_string(rule.id) +
                                              "' needs a label (=> name) and a semantic action; only "
                                              "alternatives with exactly one nonterminal may pass it through");
                }
                continue;
            }
            auto action = language_->actions.find(rule.id);
            if (action == language_->actions.end()) {
                throw Error(rule.loc, "no semantic action for the label '" + rule.label + "'");
            }
            if (action->second.kind == SemanticAction::Kind::Expression) {
                check_expr(rule, *action->second.expression);
            } else {
                for (const core::StmtPtr& s : action->second.statements) check_stmt(rule, *s);
            }
        }
    }

    void check_typing()
    {
        for (const auto& [rule_id, action] : language_->typing) {
            const Rule& rule = grammar().rule(rule_id);
            for (const TypeClause& clause : action.clauses) {
                if (clause.kind == TypeClause::Kind::Declare) check_name(rule, clause.name, clause.literal, clause.loc);
                if (clause.kind == TypeClause::Kind::Unify || clause.field) check_term(rule, clause.left, false);
                if (clause.kind != TypeClause::Kind::Scope) check_term(rule, clause.right, false);
            }
        }
    }

    /// The name in declare(name, ...) and lookup(name) must be a token child.
    void check_name(const Rule& rule, const std::string& name, bool literal, SourceLoc loc)
    {
        if (literal) return;
        if (!grammar().is_terminal(child_symbol(rule, name, loc))) {
            throw Error(loc, "'" + name + "' must be a token child (its text is the declared name) or a \"literal\"");
        }
    }

    void check_term(const Rule& rule, const TypeTerm& term, bool argument)
    {
        if (term.kind == TypeTerm::Kind::Lookup || term.kind == TypeTerm::Kind::Named || term.kind == TypeTerm::Kind::Field) {
            check_name(rule, term.name, term.literal, term.loc);
        }
        if (term.kind == TypeTerm::Kind::Field) {
            check_term(rule, term.arguments[0], false);
            return;
        }
        if (term.kind == TypeTerm::Kind::Child) {
            const Grammar& g = grammar();
            SymbolId s = child_symbol(rule, term.name, term.loc);
            if (g.is_terminal(s)) {
                throw Error(term.loc, "$" + term.name + " is a token, and tokens have no type; give the token a "
                                      "rule of its own (Lit ::= n:NUMBER => int_lit;)");
            }
            if (g.symbol(s).list_kind != ListKind::None) {
                if (!argument) {
                    throw Error(term.loc, "$" + term.name + " is a list; a list can only be an argument of a "
                                          "type constructor, as in fn($params) -> $ret");
                }
                if (g.is_terminal(g.symbol(s).list_element)) {
                    throw Error(term.loc, "$" + term.name + " is a list of tokens, and tokens have no type");
                }
            }
        }
        for (const TypeTerm& inner : term.arguments) check_term(rule, inner, true);
    }

    /// Returns the rhs symbol of the child called `name`, or throws.
    SymbolId child_symbol(const Rule& rule, const std::string& name, SourceLoc loc)
    {
        for (std::size_t i = 0; i < rule.rhs.size(); ++i) {
            if (rule.child_names[i] == name) return rule.rhs[i];
        }
        throw Error(loc, "the alternative '" + grammar().rule_to_string(rule.id) + "' (=> " + rule.label +
                             ") has no child called '" + name + "'");
    }

    /// Where a hole stands decides what it may refer to.
    enum class Position {
        Value,      // an ordinary expression
        Argument,   // a call argument: a $list expands into all its elements
        Parameter,  // a `fun` parameter: @var(list of tokens) gives one each
    };

    void check_expr(const Rule& rule, const core::Expr& e, Position position = Position::Value)
    {
        const Grammar& g = grammar();
        if (e.kind == core::Expr::Kind::Splice) {
            SymbolId s = child_symbol(rule, e.name, e.loc);
            if (g.is_terminal(s)) {
                throw Error(e.loc, "$" + e.name + " is a token; use @int(" + e.name + "), @text(" + e.name +
                                       "), @string(" + e.name + "), @var(" + e.name + ") or @global(" + e.name + ")");
            }
            if (g.symbol(s).list_kind != ListKind::None && position == Position::Value) {
                throw Error(e.loc, "$" + e.name + " is a list (" + g.symbol(s).name +
                                       "); lists can only be spliced where statements, call arguments or "
                                       "parameters are expected");
            }
        } else if (e.kind == core::Expr::Kind::Intrinsic) {
            SymbolId s = child_symbol(rule, e.name, e.loc);
            const bool token_list = g.symbol(s).list_kind != ListKind::None && g.is_terminal(g.symbol(s).list_element);
            if (token_list && position == Position::Parameter) return;  // fun (@var(names)) { ... }
            if (!g.is_terminal(s)) {
                throw Error(e.loc, std::string("@") + core::to_string(e.intrinsic) + "(...) needs a token child, but '" +
                                       e.name + "' is " + g.symbol(s).name +
                                       (token_list ? " (a list of tokens is allowed only as `fun` parameters)" : ""));
            }
        }
        Position inner = Position::Value;
        if (e.kind == core::Expr::Kind::Call || e.kind == core::Expr::Kind::Apply) inner = Position::Argument;
        if (e.kind == core::Expr::Kind::Function) inner = Position::Parameter;
        for (std::size_t i = 0; i < e.operands.size(); ++i) {
            // The function being applied is not an argument.
            bool callee = e.kind == core::Expr::Kind::Apply && i == 0;
            check_expr(rule, *e.operands[i], callee ? Position::Value : inner);
        }
        for (const core::StmtPtr& statement : e.body) check_stmt(rule, *statement);
    }

    void check_stmt(const Rule& rule, const core::Stmt& s)
    {
        if (s.kind == core::Stmt::Kind::Splice) {
            SymbolId symbol = child_symbol(rule, s.name, s.loc);
            if (grammar().is_terminal(symbol)) throw Error(s.loc, "$" + s.name + " is a token and cannot be a statement");
        }
        if (s.target) check_expr(rule, *s.target);
        if (s.value) check_expr(rule, *s.value);
        for (const core::StmtPtr& inner : s.body) check_stmt(rule, *inner);
        for (const core::StmtPtr& inner : s.else_body) check_stmt(rule, *inner);
    }
};

}  // namespace

std::unique_ptr<Language> load_language(std::shared_ptr<const SourceFile> file)
{
    // Split off an embedded program first, keeping its original line numbers.
    std::size_t separator = find_program_separator(file->text());
    std::size_t definition_end = separator == std::string::npos ? file->text().size() : separator;
    std::shared_ptr<const SourceFile> program;
    if (separator != std::string::npos) {
        std::size_t program_start = file->text().find('\n', separator);
        program_start = program_start == std::string::npos ? file->text().size() : program_start + 1;
        int first_line = file->line_column(separator).line + 1;
        program = std::make_shared<const SourceFile>(file->name(), file->text().substr(program_start), first_line);
    }

    LanguageLoader loader(file, definition_end);
    std::unique_ptr<Language> language = loader.load();
    language->embedded_program = std::move(program);
    language->automaton = std::make_shared<Lr0Automaton>(language->grammar);
    return language;
}

std::unique_ptr<Language> load_language_file(const std::string& path) { return load_language(SourceFile::load(path)); }

}  // namespace omni
