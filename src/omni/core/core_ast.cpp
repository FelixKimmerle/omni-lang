#include "core/core_ast.hpp"

namespace omni::core {

const char* to_string(BinaryOp op)
{
    switch (op) {
    case BinaryOp::Add: return "+";
    case BinaryOp::Sub: return "-";
    case BinaryOp::Mul: return "*";
    case BinaryOp::Div: return "/";
    case BinaryOp::Mod: return "%";
    case BinaryOp::Equal: return "==";
    case BinaryOp::NotEqual: return "!=";
    case BinaryOp::Less: return "<";
    case BinaryOp::LessEqual: return "<=";
    case BinaryOp::Greater: return ">";
    case BinaryOp::GreaterEqual: return ">=";
    case BinaryOp::And: return "&&";
    case BinaryOp::Or: return "||";
    }
    return "?";
}

const char* to_string(UnaryOp op)
{
    switch (op) {
    case UnaryOp::Negate: return "-";
    case UnaryOp::Not: return "!";
    case UnaryOp::AddressOf: return "&";
    case UnaryOp::Deref: return "*";
    }
    return "?";
}

const char* to_string(Intrinsic intrinsic)
{
    switch (intrinsic) {
    case Intrinsic::Text: return "text";
    case Intrinsic::String: return "string";
    case Intrinsic::Int: return "int";
    case Intrinsic::Var: return "var";
    case Intrinsic::Global: return "global";
    case Intrinsic::Local: return "local";
    }
    return "?";
}

ExprPtr make_int(std::int64_t value, SourceLoc loc)
{
    auto e = std::make_unique<Expr>();
    e->kind = Expr::Kind::Int;
    e->int_value = value;
    e->loc = loc;
    return e;
}

ExprPtr make_expr(Expr::Kind kind, SourceLoc loc)
{
    auto e = std::make_unique<Expr>();
    e->kind = kind;
    e->loc = loc;
    return e;
}

ExprPtr make_string(std::string value, SourceLoc loc)
{
    auto e = std::make_unique<Expr>();
    e->kind = Expr::Kind::String;
    e->name = std::move(value);
    e->loc = loc;
    return e;
}

ExprPtr make_variable(std::string name, SourceLoc loc)
{
    auto e = std::make_unique<Expr>();
    e->kind = Expr::Kind::Variable;
    e->name = std::move(name);
    e->loc = loc;
    return e;
}

ExprPtr make_binary(BinaryOp op, ExprPtr left, ExprPtr right, SourceLoc loc)
{
    auto e = std::make_unique<Expr>();
    e->kind = Expr::Kind::Binary;
    e->binary_op = op;
    e->operands.push_back(std::move(left));
    e->operands.push_back(std::move(right));
    e->loc = loc;
    return e;
}

ExprPtr make_unary(UnaryOp op, ExprPtr operand, SourceLoc loc)
{
    auto e = std::make_unique<Expr>();
    e->kind = Expr::Kind::Unary;
    e->unary_op = op;
    e->operands.push_back(std::move(operand));
    e->loc = loc;
    return e;
}

StmtPtr make_stmt(Stmt::Kind kind, SourceLoc loc)
{
    auto s = std::make_unique<Stmt>();
    s->kind = kind;
    s->loc = loc;
    return s;
}

// ---------------------------------------------------------------------------
// Printing. Binary expressions are fully parenthesised, which makes the
// structure (and therefore the effect of %left/%right) visible.
// ---------------------------------------------------------------------------

static std::string quote(const std::string& text)
{
    std::string out = "\"";
    for (char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\t': out += "\\t"; break;
        default: out += c;
        }
    }
    return out + "\"";
}

static void format_block(const StmtList& body, int indent, std::string& out);

/// `indent` is the indentation of the line the expression starts on; it is
/// needed for the statements inside `fun` and `do`.
static std::string format_expr(const Expr& e, int indent)
{
    auto list = [&](std::size_t first) {
        std::string out;
        for (std::size_t i = first; i < e.operands.size(); ++i) {
            out += (i > first ? ", " : "") + format_expr(*e.operands[i], indent);
        }
        return out;
    };
    switch (e.kind) {
    case Expr::Kind::Nil: return "nil";
    case Expr::Kind::Bool: return e.int_value ? "true" : "false";
    case Expr::Kind::Int: return std::to_string(e.int_value);
    case Expr::Kind::String: return quote(e.name);
    case Expr::Kind::Variable:
        if (e.declare_on_assign) return "@local(" + e.name + ")";
        return e.global_fallback ? "@global(" + e.name + ")" : e.name;
    case Expr::Kind::Binary:
        return "(" + format_expr(*e.operands[0], indent) + " " + to_string(e.binary_op) + " " +
               format_expr(*e.operands[1], indent) + ")";
    case Expr::Kind::Unary: return std::string(to_string(e.unary_op)) + format_expr(*e.operands[0], indent);
    case Expr::Kind::Call: return e.name + "(" + list(0) + ")";
    case Expr::Kind::Apply: {
        // Parenthesise a callee that is not a plain name, e.g. (fun () { ... })().
        const Expr& callee = *e.operands[0];
        std::string f = format_expr(callee, indent);
        if (callee.kind != Expr::Kind::Variable && callee.kind != Expr::Kind::Index &&
            callee.kind != Expr::Kind::Apply) {
            f = "(" + f + ")";
        }
        return f + "(" + list(1) + ")";
    }
    case Expr::Kind::Index:
        return format_expr(*e.operands[0], indent) + "[" + format_expr(*e.operands[1], indent) + "]";
    case Expr::Kind::Function: {
        std::string out = std::string(e.int_value ? "fun loose (" : "fun (") + list(0) + ") ";
        format_block(e.body, indent, out);
        out.pop_back();  // the newline after '}'
        return out;
    }
    case Expr::Kind::Block: {
        std::string out = "do ";
        format_block(e.body, indent, out);
        out.pop_back();
        return out + " in " + format_expr(*e.operands[0], indent);
    }
    case Expr::Kind::Splice: return "$" + e.name;
    case Expr::Kind::Intrinsic: return std::string("@") + to_string(e.intrinsic) + "(" + e.name + ")";
    }
    return "?";
}

std::string format_expr(const Expr& e) { return format_expr(e, 0); }



static void format_stmt(const Stmt& s, int indent, std::string& out)
{
    std::string pad(static_cast<std::size_t>(indent) * 4, ' ');
    switch (s.kind) {
    case Stmt::Kind::VarDecl:
        out += pad + "var " + format_expr(*s.target, indent) + " = " + format_expr(*s.value, indent) + ";\n";
        return;
    case Stmt::Kind::Assign:
        out += pad + format_expr(*s.target, indent) + " = " + format_expr(*s.value, indent) + ";\n";
        return;
    case Stmt::Kind::ExprStmt:
        out += pad + format_expr(*s.value, indent) + ";\n";
        return;
    case Stmt::Kind::Return:
        out += pad + (s.value ? "return " + format_expr(*s.value, indent) + ";\n" : "return;\n");
        return;
    case Stmt::Kind::Break:
        out += pad + "break;\n";
        return;
    case Stmt::Kind::If:
        out += pad + "if (" + format_expr(*s.value, indent) + ") ";
        format_block(s.body, indent, out);
        if (!s.else_body.empty()) {
            out.pop_back();  // put "else" on the closing brace's line
            out += " else ";
            format_block(s.else_body, indent, out);
        }
        return;
    case Stmt::Kind::While:
        out += pad + "while (" + format_expr(*s.value, indent) + ") ";
        format_block(s.body, indent, out);
        return;
    case Stmt::Kind::Block:
        out += pad;
        format_block(s.body, indent, out);
        return;
    case Stmt::Kind::Splice:
        out += pad + "$" + s.name + "\n";
        return;
    }
}

static void format_block(const StmtList& body, int indent, std::string& out)
{
    out += "{\n";
    for (const StmtPtr& s : body) format_stmt(*s, indent + 1, out);
    out += std::string(static_cast<std::size_t>(indent) * 4, ' ') + "}\n";
}

std::string format_statements(const StmtList& statements, int indent)
{
    std::string out;
    for (const StmtPtr& s : statements) format_stmt(*s, indent, out);
    return out;
}

namespace {
void collect_locals(const Expr& e, std::vector<const Expr*>& out);

void collect_locals(const StmtList& body, std::vector<const Expr*>& out)
{
    for (const StmtPtr& s : body) {
        if (s->kind == Stmt::Kind::Assign && s->target->kind == Expr::Kind::Variable && s->target->declare_on_assign) {
            bool seen = false;
            for (const Expr* other : out) seen = seen || other->name == s->target->name;
            if (!seen) out.push_back(s->target.get());
        }
        if (s->target) collect_locals(*s->target, out);
        if (s->value) collect_locals(*s->value, out);
        collect_locals(s->body, out);
        collect_locals(s->else_body, out);
    }
}

void collect_locals(const Expr& e, std::vector<const Expr*>& out)
{
    if (e.kind == Expr::Kind::Function) return;  // a nested function has its own locals
    for (const ExprPtr& operand : e.operands) collect_locals(*operand, out);
    collect_locals(e.body, out);
}
}  // namespace

std::vector<const Expr*> assigned_locals(const StmtList& body)
{
    std::vector<const Expr*> out;
    collect_locals(body, out);
    return out;
}

}  // namespace omni::core
