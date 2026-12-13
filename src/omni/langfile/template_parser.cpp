#include "langfile/template_parser.hpp"

#include "vm/bytecode.hpp"

#include <cerrno>
#include <cstdlib>

namespace omni {

using core::Expr;
using core::ExprPtr;
using core::Stmt;
using core::StmtList;
using core::StmtPtr;

namespace {
struct OperatorInfo {
    std::string_view text;
    int level;  // higher binds tighter
    core::BinaryOp op;
};

constexpr OperatorInfo kOperators[] = {
    {"||", 1, core::BinaryOp::Or},       {"&&", 2, core::BinaryOp::And},
    {"==", 3, core::BinaryOp::Equal},    {"!=", 3, core::BinaryOp::NotEqual},
    {"<", 4, core::BinaryOp::Less},      {"<=", 4, core::BinaryOp::LessEqual},
    {">", 4, core::BinaryOp::Greater},   {">=", 4, core::BinaryOp::GreaterEqual},
    {"+", 5, core::BinaryOp::Add},       {"-", 5, core::BinaryOp::Sub},
    {"*", 6, core::BinaryOp::Mul},       {"/", 6, core::BinaryOp::Div},
    {"%", 6, core::BinaryOp::Mod},
};

const OperatorInfo* find_operator(const MetaToken& token)
{
    if (token.kind != MetaToken::Kind::Punct) return nullptr;
    for (const OperatorInfo& info : kOperators) {
        if (info.text == token.text) return &info;
    }
    return nullptr;
}
}  // namespace

// ---------------------------------------------------------------------------
// Statements
// ---------------------------------------------------------------------------

StmtList TemplateParser::block()
{
    lexer_.expect("{", "to start a block");
    StmtList body;
    while (!lexer_.accept("}")) {
        if (lexer_.peek().kind == MetaToken::Kind::End) lexer_.fail(lexer_.peek(), "missing '}'");
        body.push_back(statement());
    }
    return body;
}

StmtPtr TemplateParser::statement()
{
    SourceLoc loc = lexer_.peek().loc;

    if (lexer_.accept("var")) {
        StmtPtr s = core::make_stmt(Stmt::Kind::VarDecl, loc);
        s->target = declaration_target();
        lexer_.expect("=", "after the variable name (variables must be initialised)");
        s->value = expression();
        lexer_.expect(";", "after the declaration");
        return s;
    }
    if (lexer_.accept("if")) {
        StmtPtr s = core::make_stmt(Stmt::Kind::If, loc);
        lexer_.expect("(", "after 'if'");
        s->value = expression();
        lexer_.expect(")", "after the condition");
        s->body = block();
        if (lexer_.accept("else")) {
            if (lexer_.check("if")) {
                s->else_body.push_back(statement());  // else if ... is an if inside the else
            } else {
                s->else_body = block();
            }
        }
        return s;
    }
    if (lexer_.accept("while")) {
        StmtPtr s = core::make_stmt(Stmt::Kind::While, loc);
        lexer_.expect("(", "after 'while'");
        s->value = expression();
        lexer_.expect(")", "after the condition");
        s->body = block();
        return s;
    }
    if (lexer_.accept("return")) {
        StmtPtr s = core::make_stmt(Stmt::Kind::Return, loc);
        if (!lexer_.accept(";")) {
            s->value = expression();
            lexer_.expect(";", "after the returned value");
        }
        return s;
    }
    if (lexer_.accept("break")) {
        lexer_.expect(";", "after 'break'");
        return core::make_stmt(Stmt::Kind::Break, loc);
    }
    if (lexer_.check("{")) {
        StmtPtr s = core::make_stmt(Stmt::Kind::Block, loc);
        s->body = block();
        return s;
    }
    ExprPtr expr;
    if (lexer_.accept("$")) {
        std::string name = lexer_.expect_identifier("after '$'").text;
        if (lexer_.check("[") || lexer_.check(".") || lexer_.check("(")) {
            // `$t[$k] = v;` or `$f(x);`: the splice starts an expression.
            ExprPtr splice = core::make_expr(Expr::Kind::Splice, loc);
            splice->name = name;
            expr = postfix_after(std::move(splice));
        } else if (lexer_.accept("=")) {  // `$target = value;`: an assignment to a spliced expression
            StmtPtr s = core::make_stmt(Stmt::Kind::Assign, loc);
            s->target = core::make_expr(Expr::Kind::Splice, loc);
            s->target->name = name;
            s->value = expression();
            lexer_.expect(";", "after the assignment");
            return s;
        } else {
            StmtPtr s = core::make_stmt(Stmt::Kind::Splice, loc);
            s->name = name;
            lexer_.accept(";");  // optional
            return s;
        }
    }

    // An expression statement or an assignment: we only know which after the
    // expression, when we see '=' or ';'.
    if (!expr) expr = expression();
    if (lexer_.accept("=")) {
        // A $splice may be assignable once filled in (a Lua `t.x` or `x`);
        // the compiler checks that.
        bool assignable = expr->kind == Expr::Kind::Variable || expr->kind == Expr::Kind::Index ||
                          expr->kind == Expr::Kind::Splice ||
                          (expr->kind == Expr::Kind::Unary && expr->unary_op == core::UnaryOp::Deref) ||
                          (expr->kind == Expr::Kind::Intrinsic && (expr->intrinsic == core::Intrinsic::Var ||
                                                                   expr->intrinsic == core::Intrinsic::Global ||
                                                                   expr->intrinsic == core::Intrinsic::Local));
        if (!assignable) throw Error(expr->loc, "cannot assign to this expression");
        StmtPtr s = core::make_stmt(Stmt::Kind::Assign, loc);
        s->target = std::move(expr);
        s->value = expression();
        lexer_.expect(";", "after the assignment");
        return s;
    }
    lexer_.expect(";", "after the expression");
    StmtPtr s = core::make_stmt(Stmt::Kind::ExprStmt, loc);
    s->value = std::move(expr);
    return s;
}

ExprPtr TemplateParser::declaration_target()
{
    if (lexer_.check("@")) {
        ExprPtr target = intrinsic(lexer_.next().loc);
        bool user_variable = target->kind == Expr::Kind::Variable ||
                             (target->kind == Expr::Kind::Intrinsic && target->intrinsic == core::Intrinsic::Var);
        if (!user_variable) throw Error(target->loc, "only @var(...) can be declared");
        return target;
    }
    MetaToken name = lexer_.expect_identifier("(a variable name)");
    return core::make_variable(name.text, name.loc);
}

// ---------------------------------------------------------------------------
// Expressions
// ---------------------------------------------------------------------------

ExprPtr TemplateParser::binary(int min_level)
{
    ExprPtr left = unary();
    while (const OperatorInfo* op = find_operator(lexer_.peek())) {
        if (op->level < min_level) break;
        SourceLoc loc = lexer_.next().loc;
        ExprPtr right = binary(op->level + 1);
        left = core::make_binary(op->op, std::move(left), std::move(right), loc);
    }
    return left;
}

ExprPtr TemplateParser::unary()
{
    SourceLoc loc = lexer_.peek().loc;
    if (lexer_.accept("-")) return core::make_unary(core::UnaryOp::Negate, unary(), loc);
    if (lexer_.accept("!")) return core::make_unary(core::UnaryOp::Not, unary(), loc);
    if (lexer_.accept("&")) return core::make_unary(core::UnaryOp::AddressOf, unary(), loc);
    if (lexer_.accept("*")) return core::make_unary(core::UnaryOp::Deref, unary(), loc);
    return postfix();
}

ExprPtr TemplateParser::postfix() { return postfix_after(primary()); }

ExprPtr TemplateParser::postfix_after(ExprPtr expr)
{
    while (true) {
        SourceLoc loc = lexer_.peek().loc;
        if (lexer_.accept("[")) {  // a[i]
            ExprPtr index = core::make_expr(Expr::Kind::Index, loc);
            index->operands.push_back(std::move(expr));
            index->operands.push_back(expression());
            lexer_.expect("]", "after the index");
            expr = std::move(index);
        } else if (lexer_.accept(".")) {  // a.name is a["name"]
            MetaToken field = lexer_.expect_identifier("after '.'");
            ExprPtr index = core::make_expr(Expr::Kind::Index, loc);
            index->operands.push_back(std::move(expr));
            index->operands.push_back(core::make_string(field.text, field.loc));
            expr = std::move(index);
        } else if (lexer_.check("(")) {  // f(args): call a function value
            ExprPtr apply = core::make_expr(Expr::Kind::Apply, loc);
            apply->operands.push_back(std::move(expr));
            for (ExprPtr& argument : arguments()) apply->operands.push_back(std::move(argument));
            expr = std::move(apply);
        } else {
            return expr;
        }
    }
}

/// '(' [expr (',' expr)*] ')'
std::vector<ExprPtr> TemplateParser::arguments()
{
    lexer_.expect("(", "to start the arguments");
    std::vector<ExprPtr> list;
    if (!lexer_.accept(")")) {
        do {
            list.push_back(expression());
        } while (lexer_.accept(","));
        lexer_.expect(")", "after the arguments");
    }
    return list;
}

ExprPtr TemplateParser::primary()
{
    MetaToken token = lexer_.next();
    switch (token.kind) {
    case MetaToken::Kind::Integer: {
        errno = 0;
        long long value = std::strtoll(token.text.c_str(), nullptr, 10);
        if (errno == ERANGE) throw Error(token.loc, "number too large");
        return core::make_int(value, token.loc);
    }
    case MetaToken::Kind::String:
        return core::make_string(token.text, token.loc);
    case MetaToken::Kind::Identifier: {
        if (token.text == "nil") return core::make_expr(Expr::Kind::Nil, token.loc);
        if (token.text == "true" || token.text == "false") {
            ExprPtr value = core::make_expr(Expr::Kind::Bool, token.loc);
            value->int_value = token.text == "true" ? 1 : 0;
            return value;
        }
        if (token.text == "fun") {
            ExprPtr function = core::make_expr(Expr::Kind::Function, token.loc);
            if (lexer_.accept("loose")) function->int_value = 1;
            lexer_.expect("(", "after 'fun'");
            if (!lexer_.accept(")")) {
                do {
                    if (lexer_.check("$")) {  // fun ($params): one parameter per element of a list child
                        ExprPtr splice = core::make_expr(Expr::Kind::Splice, lexer_.next().loc);
                        splice->name = lexer_.expect_identifier("after '$'").text;
                        function->operands.push_back(std::move(splice));
                    } else {
                        function->operands.push_back(declaration_target());
                    }
                } while (lexer_.accept(","));
                lexer_.expect(")", "after the parameters");
            }
            function->body = block();
            return function;
        }
        if (token.text == "do") {
            ExprPtr block_expr = core::make_expr(Expr::Kind::Block, token.loc);
            block_expr->body = block();
            lexer_.expect("in", "after the block of 'do { ... }' (do { statements } in result)");
            block_expr->operands.push_back(expression());
            return block_expr;
        }
        if (!lexer_.check("(") || !find_builtin(token.text)) return core::make_variable(token.text, token.loc);
        ExprPtr call = core::make_expr(Expr::Kind::Call, token.loc);  // a builtin
        call->name = token.text;
        call->operands = arguments();
        return call;
    }
    case MetaToken::Kind::Punct:
        if (token.text == "(") {
            ExprPtr inner = expression();
            lexer_.expect(")", "to close the parenthesis");
            return inner;
        }
        if (token.text == "$") {
            ExprPtr splice = core::make_expr(Expr::Kind::Splice, token.loc);
            splice->name = lexer_.expect_identifier("after '$'").text;
            return splice;
        }
        if (token.text == "@") return intrinsic(token.loc);
        break;
    default:
        break;
    }
    lexer_.fail(token, "expected an expression, found " + describe(token));
}

/// After the '@': NAME '(' (NAME | STRING) ')'. With a string,
/// @var("self") and @global("print") name a user variable directly.
ExprPtr TemplateParser::intrinsic(SourceLoc at)
{
    MetaToken which = lexer_.expect_identifier("after '@'");
    ExprPtr intrinsic = core::make_expr(Expr::Kind::Intrinsic, at);
    if (which.text == "text") intrinsic->intrinsic = core::Intrinsic::Text;
    else if (which.text == "string") intrinsic->intrinsic = core::Intrinsic::String;
    else if (which.text == "int") intrinsic->intrinsic = core::Intrinsic::Int;
    else if (which.text == "var") intrinsic->intrinsic = core::Intrinsic::Var;
    else if (which.text == "global") intrinsic->intrinsic = core::Intrinsic::Global;
    else if (which.text == "local") intrinsic->intrinsic = core::Intrinsic::Local;
    else lexer_.fail(which, "unknown intrinsic @" + which.text + " (known: @text, @string, @int, @var, @global, @local)");
    lexer_.expect("(", "after @" + which.text);
    if (lexer_.peek().kind == MetaToken::Kind::String) {
        MetaToken name = lexer_.next();
        bool is_variable = intrinsic->intrinsic == core::Intrinsic::Var || intrinsic->intrinsic == core::Intrinsic::Global ||
                           intrinsic->intrinsic == core::Intrinsic::Local;
        if (!is_variable) lexer_.fail(name, "only @var, @global and @local accept a literal name");
        lexer_.expect(")", "after the name");
        ExprPtr variable = core::make_variable("u:" + name.text, at);  // see "hygiene" in core_ast.hpp
        variable->global_fallback = intrinsic->intrinsic != core::Intrinsic::Var;
        variable->declare_on_assign = intrinsic->intrinsic == core::Intrinsic::Local;
        return variable;
    }
    intrinsic->name = lexer_.expect_identifier("(the name of a token child)").text;
    lexer_.expect(")", "after the child name");
    return intrinsic;
}

}  // namespace omni
