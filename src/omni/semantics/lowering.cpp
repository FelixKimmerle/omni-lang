#include "semantics/lowering.hpp"

#include <charconv>

namespace omni {

using core::Expr;
using core::ExprPtr;
using core::Stmt;
using core::StmtList;
using core::StmtPtr;

namespace {

class Lowerer {
public:
    Lowerer(const Language& language, const ParseTree& tree) : language_(language), tree_(tree) {}

    core::Program run()
    {
        core::Program program;
        lower_statements(tree_.root(), program.body);
        return program;
    }

private:
    const Language& language_;
    const ParseTree& tree_;

    const Grammar& grammar() const { return language_.grammar; }

    /// The semantic action of a Rule node, or nullptr for transparent rules.
    const SemanticAction* action_of(const ParseNode& node) const
    {
        auto it = language_.actions.find(node.rule);
        return it == language_.actions.end() ? nullptr : &it->second;
    }

    /// For a transparent (unlabelled, single-nonterminal) rule: that child.
    const ParseNode& transparent_child(const ParseNode& node) const
    {
        const Rule& rule = grammar().rule(node.rule);
        for (std::size_t i = 0; i < rule.rhs.size(); ++i) {
            if (!grammar().is_terminal(rule.rhs[i])) return *node.children[i];
        }
        throw Error(tree_.loc_of(node), "internal error: rule without a nonterminal is not transparent");
    }

    /// The child called `name` of a Rule node (the name was checked at load time).
    const ParseNode& child(const ParseNode& node, const std::string& name) const
    {
        const Rule& rule = grammar().rule(node.rule);
        for (std::size_t i = 0; i < rule.child_names.size(); ++i) {
            if (rule.child_names[i] == name) return *node.children[i];
        }
        throw Error(tree_.loc_of(node), "internal error: no child '" + name + "'");
    }

    std::string label_of(const ParseNode& node) const { return grammar().rule(node.rule).label; }

    // -- lowering a parse-tree node ---------------------------------------------

    ExprPtr lower_expression(const ParseNode& node)
    {
        if (node.kind != ParseNode::Kind::Rule) {
            throw Error(tree_.loc_of(node), "internal error: token or list used as an expression");
        }
        const SemanticAction* action = action_of(node);
        if (!action) return lower_expression(transparent_child(node));
        if (action->kind == SemanticAction::Kind::Statements) {
            throw Error(tree_.loc_of(node), "'" + label_of(node) + "' produces statements, but it is used where "
                                            "an expression is expected (its action is at " +
                                                action->loc.to_string() + ")");
        }
        return instantiate(*action->expression, node);
    }

    void lower_statements(const ParseNode& node, StmtList& out)
    {
        switch (node.kind) {
        case ParseNode::Kind::Token:
            throw Error(tree_.loc_of(node), "internal error: token used as a statement");
        case ParseNode::Kind::List:
            for (const ParseNode* element : node.children) lower_statements(*element, out);
            return;
        case ParseNode::Kind::Rule:
            break;
        }
        const SemanticAction* action = action_of(node);
        if (!action) {
            lower_statements(transparent_child(node), out);
            return;
        }
        if (action->kind == SemanticAction::Kind::Expression) {
            StmtPtr s = core::make_stmt(Stmt::Kind::ExprStmt, tree_.loc_of(node));
            s->value = instantiate(*action->expression, node);
            out.push_back(std::move(s));
            return;
        }
        for (const StmtPtr& statement : action->statements) instantiate(*statement, node, out);
    }

    // -- instantiating templates ----------------------------------------------------
    //
    // `node` is the parse-tree node whose action the template belongs to.

    ExprPtr instantiate(const Expr& t, const ParseNode& node)
    {
        const SourceLoc loc = tree_.loc_of(node);
        switch (t.kind) {
        case Expr::Kind::Splice:
            return lower_expression(child(node, t.name));
        case Expr::Kind::Intrinsic:
            return intrinsic(t, child(node, t.name));
        default:
            break;
        }
        // Everything else: copy the node, instantiate the operands.
        auto copy = std::make_unique<Expr>();
        copy->kind = t.kind;
        copy->loc = loc;
        copy->int_value = t.int_value;
        copy->name = t.name;
        copy->global_fallback = t.global_fallback;
        copy->declare_on_assign = t.declare_on_assign;
        copy->binary_op = t.binary_op;
        copy->unary_op = t.unary_op;
        // Argument and parameter lists may contain a list child, which
        // expands into one operand per element.
        const bool expands = t.kind == Expr::Kind::Call || t.kind == Expr::Kind::Apply || t.kind == Expr::Kind::Function;
        for (const ExprPtr& operand : t.operands) {
            if (expands) {
                instantiate_into(*operand, node, copy->operands);
            } else {
                copy->operands.push_back(instantiate(*operand, node));
            }
        }
        for (const StmtPtr& s : t.body) instantiate(*s, node, copy->body);
        return copy;
    }

    /// Instantiates one entry of an argument or parameter list into `out`:
    /// `$args` with a list child gives one argument per element, and
    /// `@var(names)` with a list of tokens gives one parameter per token.
    void instantiate_into(const Expr& t, const ParseNode& node, std::vector<ExprPtr>& out)
    {
        const bool list_hole = t.kind == Expr::Kind::Splice || t.kind == Expr::Kind::Intrinsic;
        if (list_hole) {
            const ParseNode& c = child(node, t.name);
            if (c.kind == ParseNode::Kind::List) {
                for (const ParseNode* element : c.children) {
                    out.push_back(t.kind == Expr::Kind::Splice ? lower_expression(*element) : intrinsic(t, *element));
                }
                return;
            }
        }
        out.push_back(instantiate(t, node));
    }

    void instantiate(const Stmt& t, const ParseNode& node, StmtList& out)
    {
        if (t.kind == Stmt::Kind::Splice) {
            lower_statements(child(node, t.name), out);  // splices flatten into the surrounding list
            return;
        }
        StmtPtr copy = core::make_stmt(t.kind, tree_.loc_of(node));
        if (t.target) copy->target = instantiate(*t.target, node);
        if (t.value) copy->value = instantiate(*t.value, node);
        for (const StmtPtr& s : t.body) instantiate(*s, node, copy->body);
        for (const StmtPtr& s : t.else_body) instantiate(*s, node, copy->else_body);
        out.push_back(std::move(copy));
    }

    ExprPtr intrinsic(const Expr& t, const ParseNode& token_node)
    {
        const Token& token = tree_.tokens()[static_cast<std::size_t>(token_node.token)];
        switch (t.intrinsic) {
        case core::Intrinsic::Text:
            return core::make_string(token.text, token.loc);
        case core::Intrinsic::String:
            return core::make_string(unquote(token), token.loc);
        case core::Intrinsic::Int: {
            std::int64_t value = 0;
            auto [end, error] = std::from_chars(token.text.data(), token.text.data() + token.text.size(), value);
            if (error != std::errc() || end != token.text.data() + token.text.size()) {
                throw Error(token.loc, "'" + token.text + "' is not a valid 64-bit integer");
            }
            return core::make_int(value, token.loc);
        }
        case core::Intrinsic::Var:
            return core::make_variable("u:" + token.text, token.loc);
        case core::Intrinsic::Global:
        case core::Intrinsic::Local: {
            ExprPtr variable = core::make_variable("u:" + token.text, token.loc);
            variable->global_fallback = true;
            variable->declare_on_assign = t.intrinsic == core::Intrinsic::Local;
            return variable;
        }
        }
        return nullptr;
    }

    /// "a\"b\n"  ->  a"b<newline>
    static std::string unquote(const Token& token)
    {
        const std::string& text = token.text;
        if (text.size() < 2 || text.front() != text.back() || (text.front() != '"' && text.front() != '\'')) {
            throw Error(token.loc, "@string expects a quoted string token, got " + text);
        }
        std::string out;
        for (std::size_t i = 1; i + 1 < text.size(); ++i) {
            char c = text[i];
            if (c == '\\' && i + 2 < text.size()) {
                char e = text[++i];
                out += e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == '0' ? '\0' : e;
            } else {
                out += c;
            }
        }
        return out;
    }
};

}  // namespace

core::Program lower(const Language& language, const ParseTree& tree)
{
    if (!language.has_semantics) {
        throw Error(language.file ? SourceLoc{language.file.get(), 0} : SourceLoc{},
                    "the language '" + language.name + "' has no semantics section, it can only be parsed");
    }
    return Lowerer(language, tree).run();
}

}  // namespace omni
