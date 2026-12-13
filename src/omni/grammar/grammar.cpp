#include "grammar/grammar.hpp"

namespace omni {

SymbolId Grammar::add_terminal(const std::string& name, SourceLoc loc)
{
    if (by_name_.count(name)) {
        throw Error(loc, "the name '" + name + "' is already used");
    }
    Symbol symbol;
    symbol.name = name;
    symbol.kind = SymbolKind::Terminal;
    symbol.first_use = loc;
    symbols_.push_back(std::move(symbol));
    SymbolId id = static_cast<SymbolId>(symbols_.size()) - 1;
    by_name_[name] = id;
    return id;
}

SymbolId Grammar::nonterminal(const std::string& name, SourceLoc loc)
{
    if (auto existing = find(name)) {
        if (is_terminal(*existing)) {
            throw Error(loc, "'" + name + "' is a token, it cannot have grammar rules");
        }
        return *existing;
    }
    Symbol symbol;
    symbol.name = name;
    symbol.kind = SymbolKind::Nonterminal;
    symbol.first_use = loc;
    symbols_.push_back(std::move(symbol));
    SymbolId id = static_cast<SymbolId>(symbols_.size()) - 1;
    by_name_[name] = id;
    return id;
}

SymbolId Grammar::list_of(SymbolId element, ListKind kind, SourceLoc loc, SymbolId separator)
{
    const char* suffix = kind == ListKind::Star ? "*" : kind == ListKind::Plus ? "+" : "?";
    std::string name = separator < 0 ? symbol(element).name + suffix
                                     : "{" + symbol(element).name + " " + symbol(separator).name + "}" + suffix;
    if (auto existing = find(name)) {
        return *existing;
    }
    // Create the {X sep}+ helper first: {X sep}* is defined in terms of it.
    SymbolId plus = -1;
    if (separator >= 0 && kind == ListKind::Star) plus = list_of(element, ListKind::Plus, loc, separator);

    SymbolId list = nonterminal(name, loc);
    symbols_[static_cast<std::size_t>(list)].list_kind = kind;
    symbols_[static_cast<std::size_t>(list)].list_element = element;
    symbols_[static_cast<std::size_t>(list)].list_separator = separator;

    auto add = [&](std::vector<SymbolId> rhs) {
        Rule rule;
        rule.lhs = list;
        rule.child_names.assign(rhs.size(), "");
        rule.rhs = std::move(rhs);
        rule.loc = loc;
        add_rule(std::move(rule));
    };
    // All helpers are left-recursive: Earley handles left recursion without
    // extra cost, and the tree builder can then flatten them (parse_tree.cpp).
    if (separator >= 0) {
        if (kind == ListKind::Plus) {  // L ::= X | L sep X
            add({element});
            add({list, separator, element});
        } else {  // L ::= ε | {X sep}+
            add({});
            add({plus});
        }
        return list;
    }
    switch (kind) {
    case ListKind::Star:  // L ::= ε | L X
        add({});
        add({list, element});
        break;
    case ListKind::Plus:  // L ::= X | L X
        add({element});
        add({list, element});
        break;
    case ListKind::Optional:  // L ::= ε | X
        add({});
        add({element});
        break;
    case ListKind::None:
        break;
    }
    return list;
}

RuleId Grammar::add_rule(Rule rule)
{
    rule.id = static_cast<RuleId>(rules_.size());
    symbols_[static_cast<std::size_t>(rule.lhs)].rules.push_back(rule.id);
    rules_.push_back(std::move(rule));
    return rules_.back().id;
}

void Grammar::finalize(SymbolId start)
{
    for (const Symbol& symbol : symbols_) {
        if (symbol.kind == SymbolKind::Nonterminal && symbol.rules.empty()) {
            throw Error(symbol.first_use,
                        "'" + symbol.name + "' is used but has no rules (and is not a declared token)");
        }
    }

    // The augmented start rule. Earley's thesis writes it as  φ → R ⊣ ; we
    // do not need the end marker ⊣ because we know where the input ends.
    start_symbol_ = start;
    SymbolId augmented = nonterminal("<start>", symbol(start).first_use);
    Rule rule;
    rule.lhs = augmented;
    rule.rhs = {start};
    rule.child_names = {""};
    rule.loc = symbol(start).first_use;
    start_rule_ = add_rule(std::move(rule));

    compute_nullable();
}

void Grammar::compute_nullable()
{
    // A classic fixed-point iteration: a nonterminal is nullable if some rule
    // has only nullable symbols on its right side (an empty right side counts).
    // Each round can only add new nullable symbols, so after at most
    // |symbols| rounds nothing changes any more and we are done.
    bool changed = true;
    while (changed) {
        changed = false;
        for (const Rule& rule : rules_) {
            Symbol& lhs = symbols_[static_cast<std::size_t>(rule.lhs)];
            if (lhs.nullable) continue;
            bool all_nullable = true;
            for (SymbolId s : rule.rhs) {
                if (!symbol(s).nullable) {  // terminals are never nullable
                    all_nullable = false;
                    break;
                }
            }
            if (all_nullable) {
                lhs.nullable = true;
                lhs.epsilon_rule = rule.id;  // its rhs symbols were proven earlier
                changed = true;
            }
        }
    }
}

std::optional<SymbolId> Grammar::find(const std::string& name) const
{
    auto it = by_name_.find(name);
    if (it == by_name_.end()) return std::nullopt;
    return it->second;
}

std::string Grammar::rule_to_string(RuleId id, int dot) const
{
    const Rule& r = rule(id);
    std::string out = symbol(r.lhs).name + " →";
    for (std::size_t i = 0; i <= r.rhs.size(); ++i) {
        if (static_cast<int>(i) == dot) out += " •";
        if (i < r.rhs.size()) out += " " + symbol(r.rhs[i]).name;
    }
    if (r.rhs.empty() && dot < 0) out += " ε";
    return out;
}

std::string Grammar::to_string() const
{
    std::string out;
    for (const Rule& r : rules_) {
        out += rule_to_string(r.id);
        if (!r.label.empty()) out += "   => " + r.label;
        if (r.precedence >= 0) {
            const char* assoc = r.assoc == Assoc::Left    ? "left"
                                : r.assoc == Assoc::Right ? "right"
                                : r.assoc == Assoc::NonAssoc ? "nonassoc"
                                                           : "prec";
            out += std::string("   %") + assoc + " " + std::to_string(r.precedence);
        }
        out += "\n";
    }
    out += "nullable:";
    for (const Symbol& s : symbols_) {
        if (s.nullable) out += " " + s.name;
    }
    out += "\n";
    return out;
}

}  // namespace omni
