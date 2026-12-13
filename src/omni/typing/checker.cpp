#include "typing/checker.hpp"

#include <map>

namespace omni {

namespace {

class TypeChecker {
public:
    TypeChecker(const Language& language, const ParseTree& tree, TypeInfo& info)
        : language_(language), tree_(tree), info_(info)
    {
    }

    void run()
    {
        scopes_.emplace_back();  // the outermost scope, for top-level declarations
        visit(tree_.root());
    }

private:
    const Language& language_;
    const ParseTree& tree_;
    TypeInfo& info_;

    /// The environment: a stack of scopes, each a list of (name, type).
    std::vector<std::vector<std::pair<std::string, TypeId>>> scopes_;
    /// The fields of struct types: (constructor name, field name) -> type.
    std::map<std::pair<std::string, std::string>, TypeId> fields_;
    /// The inherited attributes currently set, innermost last.
    std::vector<std::pair<std::string, TypeId>> inherited_;

    /// What the clauses of one node can refer to.
    struct Context {
        const ParseNode& node;
        std::map<std::string, TypeId> fresh;  // ?name: one variable per name and node
    };

    const Grammar& grammar() const { return language_.grammar; }
    TypeStore& store() { return info_.store; }

    TypeId type_of(const ParseNode& node)
    {
        auto [it, inserted] = info_.node_types.try_emplace(&node, 0);
        if (inserted) it->second = store().fresh();
        return it->second;
    }

    const ParseNode& child(const ParseNode& node, const std::string& name) const
    {
        const Rule& rule = grammar().rule(node.rule);
        for (std::size_t i = 0; i < rule.child_names.size(); ++i) {
            if (rule.child_names[i] == name) return *node.children[i];
        }
        throw Error(tree_.loc_of(node), "internal error: no child '" + name + "'");
    }

    // -- the walk -------------------------------------------------------------------

    void visit(const ParseNode& node)
    {
        if (node.kind == ParseNode::Kind::Token) return;
        if (node.kind == ParseNode::Kind::List) {
            for (const ParseNode* element : node.children) visit(*element);
            return;
        }
        const Rule& rule = grammar().rule(node.rule);
        auto action = language_.typing.find(node.rule);
        if (action == language_.typing.end()) {
            for (const ParseNode* c : node.children) visit(*c);
            if (rule.label.empty()) pass_through(node, rule);
            return;
        }

        Context context{node, {}};
        const std::vector<TypeClause>& clauses = action->second.clauses;
        const std::size_t inherited_before = inherited_.size();  // everything set from here on is removed at the end
        bool opens_scope = false;
        for (const TypeClause& clause : clauses) {
            if (clause.kind == TypeClause::Kind::Scope) opens_scope = true;
            if (clause.before) apply(clause, context);
        }
        if (opens_scope) scopes_.emplace_back();
        const std::size_t inherited_own = inherited_.size();  // after the `before ^x := ...` settings
        std::vector<std::pair<std::string, TypeId>> settings;  // evaluated first, so they see the parent's values
        for (const TypeClause& clause : clauses) {
            if (clause.kind == TypeClause::Kind::Set && !clause.before) settings.emplace_back(clause.name, term(clause.right, context));
        }
        inherited_.insert(inherited_.end(), settings.begin(), settings.end());

        for (const ParseNode* c : node.children) visit(*c);

        inherited_.resize(inherited_own);  // the settings for the children end here
        if (opens_scope) scopes_.pop_back();
        for (const TypeClause& clause : clauses) {
            if (!clause.before && clause.kind != TypeClause::Kind::Set && clause.kind != TypeClause::Kind::Scope) {
                apply(clause, context);
            }
        }
        inherited_.resize(inherited_before);
    }

    /// An unlabelled rule with one nonterminal has that child's type.
    void pass_through(const ParseNode& node, const Rule& rule)
    {
        for (std::size_t i = 0; i < rule.rhs.size(); ++i) {
            if (grammar().is_terminal(rule.rhs[i])) continue;
            if (node.children[i]->kind != ParseNode::Kind::Rule) return;  // a list: no type to pass
            unify(type_of(node), type_of(*node.children[i]), tree_.loc_of(node));
            return;
        }
    }

    // -- clauses ----------------------------------------------------------------------

    void apply(const TypeClause& clause, Context& context)
    {
        switch (clause.kind) {
        case TypeClause::Kind::Scope:
            return;  // handled by visit
        case TypeClause::Kind::Set:  // only with `before`: the node's own clauses can then read it
            inherited_.emplace_back(clause.name, term(clause.right, context));
            return;
        case TypeClause::Kind::Unify:
            unify(term(clause.left, context), term(clause.right, context), where(clause.left, context));
            return;
        case TypeClause::Kind::Declare: {
            auto [name, loc] = name_of(clause.name, clause.literal, context);
            if (clause.field) {
                std::string owner = struct_name(term(clause.left, context), name, loc);
                if (!fields_.emplace(std::pair(owner, name), term(clause.right, context)).second) {
                    throw Error(loc, "'" + owner + "' already has a field '" + name + "'");
                }
                return;
            }
            const std::string key = environment_key(name, clause.space);
            for (const auto& [declared, type] : scopes_.back()) {
                if (declared == key) throw Error(loc, described(name, clause.space) + " is already declared in this scope");
            }
            scopes_.back().emplace_back(key, term(clause.right, context));
            return;
        }
        }
    }

    /// Names in a namespace are stored as "space name" (a space cannot occur
    /// in a token's name, so the namespaces cannot clash).
    static std::string environment_key(const std::string& name, const std::string& space)
    {
        return space.empty() ? name : space + " " + name;
    }

    /// 'x' or, in a namespace, "the type 'Point'" (for messages).
    static std::string described(const std::string& name, const std::string& space)
    {
        return (space.empty() ? "" : "the " + space + " ") + "'" + name + "'";
    }

    /// The constructor name of a struct type whose field `field` is used.
    std::string struct_name(TypeId type, const std::string& field, SourceLoc loc)
    {
        std::string name = store().constructor_name(type);
        if (name.empty()) {
            std::map<TypeId, std::string> names;
            throw Error(loc, "the type is not known here (it is " + store().to_string(type, &names) + "), so the field '" + field +
                                 "' cannot be found; declare the type explicitly");
        }
        return name;
    }

    /// The name a declare or lookup refers to, and where to report problems with it.
    std::pair<std::string, SourceLoc> name_of(const std::string& name, bool literal, const Context& context)
    {
        if (literal) return {name, tree_.loc_of(context.node)};
        const ParseNode& token_node = child(context.node, name);
        const Token& token = tree_.tokens()[static_cast<std::size_t>(token_node.token)];
        return {token.text, token.loc};
    }

    SourceLoc where(const TypeTerm& t, const Context& context)
    {
        if (t.kind == TypeTerm::Kind::Child) return tree_.loc_of(child(context.node, t.name));
        return tree_.loc_of(context.node);
    }

    // -- terms ------------------------------------------------------------------------

    TypeId term(const TypeTerm& t, Context& context)
    {
        switch (t.kind) {
        case TypeTerm::Kind::Self:
            return type_of(context.node);
        case TypeTerm::Kind::Child: {
            const ParseNode& c = child(context.node, t.name);
            if (c.kind != ParseNode::Kind::Rule) {
                throw Error(tree_.loc_of(c), "internal error: $" + t.name + " is a list, not a single node");
            }
            return type_of(c);
        }
        case TypeTerm::Kind::Fresh: {
            auto [it, inserted] = context.fresh.try_emplace(t.name, 0);
            if (inserted) it->second = store().fresh();
            return it->second;
        }
        case TypeTerm::Kind::Inherited:
            for (auto it = inherited_.rbegin(); it != inherited_.rend(); ++it) {
                if (it->first == t.name) return it->second;
            }
            throw Error(tree_.loc_of(context.node), "^" + t.name + " is not set here: no enclosing construct sets it with ^" +
                                                        t.name + " := ...");
        case TypeTerm::Kind::Lookup: {
            auto [name, loc] = name_of(t.name, t.literal, context);
            const std::string key = environment_key(name, t.space);
            for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
                for (auto it = scope->rbegin(); it != scope->rend(); ++it) {
                    if (it->first == key) return it->second;
                }
            }
            throw Error(loc, described(name, t.space) + " is not declared");
        }
        case TypeTerm::Kind::Named:
            return store().constructor(name_of(t.name, t.literal, context).first);
        case TypeTerm::Kind::Field: {
            TypeId object = term(t.arguments[0], context);
            auto [field, loc] = name_of(t.name, t.literal, context);
            auto found = fields_.find(std::pair(struct_name(object, field, loc), field));
            if (found == fields_.end()) throw Error(loc, "'" + store().to_string(object) + "' has no field '" + field + "'");
            return found->second;
        }
        case TypeTerm::Kind::Constructor: {
            std::vector<TypeId> arguments;
            for (const TypeTerm& argument : t.arguments) {
                // A list child stands for the types of all its elements.
                if (argument.kind == TypeTerm::Kind::Child) {
                    const ParseNode& c = child(context.node, argument.name);
                    if (c.kind == ParseNode::Kind::List) {
                        for (const ParseNode* element : c.children) arguments.push_back(type_of(*element));
                        continue;
                    }
                }
                arguments.push_back(term(argument, context));
            }
            return store().constructor(t.name, std::move(arguments), t.arrow);
        }
        }
        return store().fresh();
    }

    void unify(TypeId found, TypeId expected, SourceLoc loc)
    {
        TypeStore::Mismatch why{};
        if (store().unify(found, expected, why)) return;
        std::map<TypeId, std::string> names;
        if (why.kind == TypeStore::Mismatch::Kind::Infinite) {
            std::string variable = store().to_string(why.found, &names);
            throw Error(loc, "infinite type: " + variable + " would have to contain itself (" +
                                 store().to_string(why.expected, &names) + ")");
        }
        // Report the types as the clause wrote them (found = expected), even
        // if the store found the clash the other way round.
        std::string found_text = store().to_string(found, &names);
        throw Error(loc, "type mismatch: found " + found_text + ", expected " + store().to_string(expected, &names));
    }
};

}  // namespace

TypeInfo check_types(const Language& language, const ParseTree& tree)
{
    TypeInfo info;
    if (!language.has_typing) return info;
    TypeChecker(language, tree, info).run();
    return info;
}

std::string TypeInfo::dump(const ParseTree& tree)
{
    return tree.dump([this](const ParseNode& node) -> std::string {
        auto it = node_types.find(&node);
        return it == node_types.end() ? "" : "  : " + store.to_string(it->second);
    });
}

}  // namespace omni
