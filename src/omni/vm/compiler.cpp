#include "vm/compiler.hpp"

#include <optional>
#include <unordered_set>

namespace omni {

using core::Expr;
using core::Stmt;
using core::StmtList;

namespace {

/// Show user variables by their source name, not the internal "u:x".
std::string shown(const std::string& name) { return name.rfind("u:", 0) == 0 ? name.substr(2) : name; }

/// The @local variables of a function that are not also its parameters.
/// Both passes declare them right after the parameters.
std::vector<const Expr*> function_locals(const Expr& function)
{
    std::vector<const Expr*> locals;
    for (const Expr* local : core::assigned_locals(function.body)) {
        bool parameter = false;
        for (const core::ExprPtr& p : function.operands) parameter = parameter || p->name == local->name;
        if (!parameter) locals.push_back(local);
    }
    return locals;
}

// ---------------------------------------------------------------------------
// Pass 1: which declarations are captured by an inner function?
// ---------------------------------------------------------------------------
//
// A declaration is identified by its Expr node: the target of a `var`, or a
// parameter of a `fun`. This pass must follow exactly the same scoping rules
// as the compiler below; each `scopes_` entry remembers the function nesting
// depth it belongs to. Finding a name in a scope of a smaller depth means the
// current function reaches outside itself: that declaration is captured.
//
// A variable whose ADDRESS is taken (&x) needs a cell for the same reason:
// something other than the variable's own slot (the pointer) must reach it.
// C compilers make the same decision: a variable whose address is taken
// ("escapes") cannot live in a register and gets a place in memory.

class CaptureAnalysis {
public:
    std::unordered_set<const Expr*> run(const core::Program& program)
    {
        scopes_.push_back(Scope{0, {}});
        statements(program.body);
        return std::move(captured_);
    }

private:
    struct Scope {
        int depth;
        std::vector<std::pair<std::string, const Expr*>> names;
    };
    std::vector<Scope> scopes_;
    int depth_ = 0;
    std::unordered_set<const Expr*> captured_;

    void declare(const Expr& target) { scopes_.back().names.emplace_back(target.name, &target); }

    void use(const std::string& name, bool address_taken = false)
    {
        for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
            for (auto it = scope->names.rbegin(); it != scope->names.rend(); ++it) {
                if (it->first != name) continue;
                if (scope->depth < depth_ || address_taken) captured_.insert(it->second);
                return;
            }
        }
    }

    void scoped(const StmtList& body)
    {
        scopes_.push_back(Scope{depth_, {}});
        statements(body);
        scopes_.pop_back();
    }

    void statements(const StmtList& body)
    {
        for (const core::StmtPtr& s : body) statement(*s);
    }

    void statement(const Stmt& s)
    {
        switch (s.kind) {
        case Stmt::Kind::VarDecl:
            expression(*s.value);  // before the declaration, as in the compiler
            declare(*s.target);
            return;
        case Stmt::Kind::If:
            expression(*s.value);
            scoped(s.body);
            scoped(s.else_body);
            return;
        case Stmt::Kind::While:
            expression(*s.value);
            scoped(s.body);
            return;
        case Stmt::Kind::Block:
            scoped(s.body);
            return;
        default:
            if (s.target) expression(*s.target);
            if (s.value) expression(*s.value);
            return;
        }
    }

    void expression(const Expr& e)
    {
        switch (e.kind) {
        case Expr::Kind::Variable:
            use(e.name);
            return;
        case Expr::Kind::Unary:
            if (e.unary_op == core::UnaryOp::AddressOf && e.operands[0]->kind == Expr::Kind::Variable) {
                use(e.operands[0]->name, true);
                return;
            }
            expression(*e.operands[0]);
            return;
        case Expr::Kind::Function:
            ++depth_;
            scopes_.push_back(Scope{depth_, {}});
            for (const core::ExprPtr& parameter : e.operands) declare(*parameter);
            for (const Expr* local : function_locals(e)) declare(*local);
            statements(e.body);
            scopes_.pop_back();
            --depth_;
            return;
        case Expr::Kind::Block:
            scopes_.push_back(Scope{depth_, {}});
            statements(e.body);
            expression(*e.operands[0]);
            scopes_.pop_back();
            return;
        default:
            for (const core::ExprPtr& operand : e.operands) expression(*operand);
            return;
        }
    }
};

// ---------------------------------------------------------------------------
// Pass 2: code generation
// ---------------------------------------------------------------------------

class Compiler {
public:
    explicit Compiler(std::unordered_set<const Expr*> captured) : captured_(std::move(captured)) {}

    Chunk run(const core::Program& program)
    {
        begin_function("main", 0);
        statements(program.body);
        emit(OpCode::Halt, SourceLoc{});
        functions_.pop_back();
        return std::move(chunk_);
    }

private:
    struct Local {
        std::string name;
        int slot;
        bool boxed;  // lives in a cell because a closure captures it
    };
    /// The compiler's state for one function being compiled. Functions nest,
    /// so these form a stack: functions_.back() is the innermost.
    struct FunctionState {
        FunctionProto* proto;
        std::vector<std::vector<Local>> scopes;
        std::vector<std::vector<std::size_t>> loops;  // per enclosing loop: its `break` jumps
    };

    /// Where a name refers to (see "VARIABLES" in vm/bytecode.hpp).
    struct Resolution {
        enum class Kind { Local, Capture, Global, Builtin } kind;
        int index;
        bool boxed = false;
    };

    Chunk chunk_;
    std::vector<FunctionState> functions_;
    std::unordered_set<const Expr*> captured_;

    FunctionState& current() { return functions_.back(); }
    FunctionProto& proto() { return *functions_.back().proto; }

    void begin_function(std::string name, int arity)
    {
        chunk_.functions.push_back(std::make_unique<FunctionProto>());
        FunctionProto* fn = chunk_.functions.back().get();
        fn->name = std::move(name);
        fn->arity = arity;
        functions_.push_back(FunctionState{fn, {{}}, {}});
    }

    // -- emitting code ----------------------------------------------------------

    /// Appends an instruction and returns its index (needed for patching).
    std::size_t emit(OpCode op, SourceLoc loc, std::int32_t a = 0, std::int32_t b = 0)
    {
        proto().code.push_back(Instruction{op, a, b});
        proto().locations.push_back(loc);
        return proto().code.size() - 1;
    }

    std::int32_t here() { return static_cast<std::int32_t>(proto().code.size()); }

    /// Sets the target of the jump at `jump` to the current end of the code.
    void patch_to_here(std::size_t jump) { proto().code[jump].a = here(); }

    std::int32_t constant(Value value)
    {
        proto().constants.push_back(std::move(value));
        return static_cast<std::int32_t>(proto().constants.size() - 1);
    }

    void emit_constant(Value value, SourceLoc loc) { emit(OpCode::Const, loc, constant(std::move(value))); }

    // -- variables --------------------------------------------------------------

    /// Declares the variable `target` (a `var` target or a parameter) in the
    /// innermost scope and returns its slot.
    Local declare(const Expr& target)
    {
        Local local{target.name, static_cast<int>(proto().local_names.size()), captured_.count(&target) > 0};
        proto().local_names.push_back(target.name);
        current().scopes.back().push_back(local);
        return local;
    }

    /// Looks `name` up in function `level` (0 = main) and, if it is not
    /// found there, in the functions around it. A variable found in an
    /// enclosing function becomes a capture of every function in between.
    std::optional<Resolution> resolve_in(const std::string& name, std::size_t level)
    {
        FunctionState& fn = functions_[level];
        for (auto scope = fn.scopes.rbegin(); scope != fn.scopes.rend(); ++scope) {
            for (auto local = scope->rbegin(); local != scope->rend(); ++local) {
                if (local->name == name) return Resolution{Resolution::Kind::Local, local->slot, local->boxed};
            }
        }
        if (level == 0) return std::nullopt;
        std::optional<Resolution> outer = resolve_in(name, level - 1);
        if (!outer) return std::nullopt;
        if (outer->kind == Resolution::Kind::Local && !outer->boxed) {
            throw Error(SourceLoc{}, "internal error: captured variable '" + name + "' was not boxed");
        }
        Capture capture{outer->kind == Resolution::Kind::Local, outer->index, shown(name)};
        std::vector<Capture>& captures = fn.proto->captures;
        for (std::size_t i = 0; i < captures.size(); ++i) {
            if (captures[i].from_local == capture.from_local && captures[i].index == capture.index) {
                return Resolution{Resolution::Kind::Capture, static_cast<int>(i)};
            }
        }
        captures.push_back(capture);
        return Resolution{Resolution::Kind::Capture, static_cast<int>(captures.size()) - 1};
    }

    /// Resolves a Variable expression, including the global and builtin cases.
    std::optional<Resolution> resolve(const Expr& variable)
    {
        if (auto found = resolve_in(variable.name, functions_.size() - 1)) return found;
        if (variable.global_fallback) return Resolution{Resolution::Kind::Global, constant(Value::string(shown(variable.name)))};
        if (const BuiltinInfo* builtin = find_builtin(variable.name)) {
            return Resolution{Resolution::Kind::Builtin, static_cast<int>(builtin->id)};
        }
        return std::nullopt;
    }

    [[noreturn]] void undeclared(const Expr& variable)
    {
        throw Error(variable.loc, "the variable '" + shown(variable.name) + "' is not declared");
    }

    void load(const Expr& variable)
    {
        std::optional<Resolution> r = resolve(variable);
        if (!r) undeclared(variable);
        switch (r->kind) {
        case Resolution::Kind::Local: emit(r->boxed ? OpCode::LoadCell : OpCode::LoadLocal, variable.loc, r->index); return;
        case Resolution::Kind::Capture: emit(OpCode::LoadCapture, variable.loc, r->index); return;
        case Resolution::Kind::Global: emit(OpCode::LoadGlobal, variable.loc, r->index); return;
        case Resolution::Kind::Builtin: emit(OpCode::LoadBuiltin, variable.loc, r->index); return;
        }
    }

    /// Stores the value on top of the stack into `variable`.
    void store(const Expr& variable, SourceLoc loc)
    {
        std::optional<Resolution> r = resolve(variable);
        if (!r) undeclared(variable);
        switch (r->kind) {
        case Resolution::Kind::Local: emit(r->boxed ? OpCode::StoreCell : OpCode::StoreLocal, loc, r->index); return;
        case Resolution::Kind::Capture: emit(OpCode::StoreCapture, loc, r->index); return;
        case Resolution::Kind::Global: emit(OpCode::StoreGlobal, loc, r->index); return;
        case Resolution::Kind::Builtin: break;
        }
        throw Error(variable.loc, "cannot assign to the builtin function '" + variable.name + "'");
    }

    void scoped_block(const StmtList& body)
    {
        current().scopes.emplace_back();
        statements(body);
        current().scopes.pop_back();
    }

    // -- statements ---------------------------------------------------------------

    void statements(const StmtList& body)
    {
        for (const core::StmtPtr& s : body) statement(*s);
    }

    void statement(const Stmt& s)
    {
        switch (s.kind) {
        case Stmt::Kind::VarDecl: {
            // The initialiser is compiled *before* the name is declared, so in
            // `var x = x + 1;` the right side still means the outer x.
            expression(*s.value);
            Local local = declare(*s.target);
            emit(local.boxed ? OpCode::NewCell : OpCode::StoreLocal, s.loc, local.slot);
            return;
        }
        case Stmt::Kind::Assign:
            if (s.target->kind == Expr::Kind::Index) {
                expression(*s.target->operands[0]);  // the array or table
                expression(*s.target->operands[1]);  // the index or key
                expression(*s.value);
                emit(OpCode::IndexSet, s.loc);
            } else if (s.target->kind == Expr::Kind::Variable) {
                expression(*s.value);
                store(*s.target, s.loc);
            } else if (s.target->kind == Expr::Kind::Unary && s.target->unary_op == core::UnaryOp::Deref) {
                expression(*s.target->operands[0]);  // the pointer
                expression(*s.value);
                emit(OpCode::Store, s.loc);
            } else {
                throw Error(s.target->loc, "cannot assign to this expression");
            }
            return;
        case Stmt::Kind::ExprStmt:
            expression(*s.value);
            emit(OpCode::Pop, s.loc);  // every expression leaves exactly one value
            return;
        case Stmt::Kind::If: {
            expression(*s.value);
            std::size_t to_else = emit(OpCode::JumpIfFalse, s.loc);
            scoped_block(s.body);
            if (s.else_body.empty()) {
                patch_to_here(to_else);
            } else {
                std::size_t to_end = emit(OpCode::Jump, s.loc);
                patch_to_here(to_else);
                scoped_block(s.else_body);
                patch_to_here(to_end);
            }
            return;
        }
        case Stmt::Kind::While: {
            std::int32_t start = here();
            expression(*s.value);
            std::size_t to_end = emit(OpCode::JumpIfFalse, s.loc);
            current().loops.emplace_back();
            scoped_block(s.body);
            emit(OpCode::Jump, s.loc, start);
            patch_to_here(to_end);
            for (std::size_t jump : current().loops.back()) patch_to_here(jump);
            current().loops.pop_back();
            return;
        }
        case Stmt::Kind::Break:
            if (current().loops.empty()) throw Error(s.loc, "'break' outside of a loop");
            current().loops.back().push_back(emit(OpCode::Jump, s.loc));
            return;
        case Stmt::Kind::Return:
            if (functions_.size() == 1) throw Error(s.loc, "'return' outside of a function");
            if (s.value) expression(*s.value);
            else emit_constant(Value::nil(), s.loc);
            emit(OpCode::Return, s.loc);
            return;
        case Stmt::Kind::Block:
            scoped_block(s.body);
            return;
        case Stmt::Kind::Splice:
            break;
        }
        throw Error(s.loc, "internal error: template hole left in the program");
    }

    // -- expressions --------------------------------------------------------------

    void expression(const Expr& e)
    {
        switch (e.kind) {
        case Expr::Kind::Nil:
            emit_constant(Value::nil(), e.loc);
            return;
        case Expr::Kind::Bool:
            emit_constant(Value::boolean(e.int_value != 0), e.loc);
            return;
        case Expr::Kind::Int:
            emit_constant(Value::integer(e.int_value), e.loc);
            return;
        case Expr::Kind::String:
            emit_constant(Value::string(e.name), e.loc);
            return;
        case Expr::Kind::Variable:
            load(e);
            return;
        case Expr::Kind::Unary:
            if (e.unary_op == core::UnaryOp::AddressOf) {
                address(*e.operands[0], e.loc);
                return;
            }
            expression(*e.operands[0]);
            switch (e.unary_op) {
            case core::UnaryOp::Negate: emit(OpCode::Negate, e.loc); break;
            case core::UnaryOp::Not: emit(OpCode::Not, e.loc); break;
            case core::UnaryOp::Deref: emit(OpCode::Load, e.loc); break;
            case core::UnaryOp::AddressOf: break;
            }
            return;
        case Expr::Kind::Binary:
            binary(e);
            return;
        case Expr::Kind::Index:
            expression(*e.operands[0]);
            expression(*e.operands[1]);
            emit(OpCode::IndexGet, e.loc);
            return;
        case Expr::Kind::Call:
            call_builtin(e);
            return;
        case Expr::Kind::Apply: {
            const Expr& callee = *e.operands[0];
            if (callee.kind == Expr::Kind::Variable && !resolve(callee)) {
                throw Error(callee.loc, "'" + shown(callee.name) + "' is neither a builtin function nor a declared variable");
            }
            for (const core::ExprPtr& operand : e.operands) expression(*operand);  // the callee, then the arguments
            emit(OpCode::Call, e.loc, static_cast<std::int32_t>(e.operands.size() - 1));
            return;
        }
        case Expr::Kind::Function:
            function(e);
            return;
        case Expr::Kind::Block:
            current().scopes.emplace_back();
            statements(e.body);
            expression(*e.operands[0]);
            current().scopes.pop_back();
            return;
        case Expr::Kind::Splice:
        case Expr::Kind::Intrinsic:
            break;
        }
        throw Error(e.loc, "internal error: template hole left in the program");
    }

    /// &place: a pointer to a variable (its cell; pass 1 made sure there
    /// is one) or to an element.
    void address(const Expr& place, SourceLoc loc)
    {
        if (place.kind == Expr::Kind::Variable) {
            std::optional<Resolution> r = resolve(place);
            if (!r) undeclared(place);
            switch (r->kind) {
            case Resolution::Kind::Local:
                if (!r->boxed) throw Error(place.loc, "internal error: '" + shown(place.name) + "' has no cell");
                emit(OpCode::AddressLocal, loc, r->index);
                return;
            case Resolution::Kind::Capture: emit(OpCode::AddressCapture, loc, r->index); return;
            case Resolution::Kind::Global:
                throw Error(place.loc, "cannot take the address of the global variable '" + shown(place.name) + "'");
            case Resolution::Kind::Builtin:
                throw Error(place.loc, "cannot take the address of the builtin function '" + place.name + "'");
            }
        }
        if (place.kind == Expr::Kind::Index) {
            expression(*place.operands[0]);
            expression(*place.operands[1]);
            emit(OpCode::AddressIndex, loc);
            return;
        }
        if (place.kind == Expr::Kind::Unary && place.unary_op == core::UnaryOp::Deref) {
            expression(*place.operands[0]);  // &*p is p
            return;
        }
        throw Error(place.loc, "cannot take the address of this expression: only of variables, elements and fields");
    }

    void call_builtin(const Expr& e)
    {
        const BuiltinInfo* builtin = find_builtin(e.name);
        if (!builtin) throw Error(e.loc, "unknown function '" + e.name + "'");
        int count = static_cast<int>(e.operands.size());
        if (builtin->arity >= 0 && builtin->arity != count) {
            throw Error(e.loc, e.name + " expects " + std::to_string(builtin->arity) + " argument(s), got " +
                                   std::to_string(count));
        }
        for (const core::ExprPtr& argument : e.operands) expression(*argument);
        emit(OpCode::CallBuiltin, e.loc, static_cast<std::int32_t>(builtin->id), count);
    }

    /// Compiles the body into a new prototype, then emits MakeClosure in the
    /// enclosing function. Captures are collected while the body compiles,
    /// so they are complete by the time MakeClosure runs.
    void function(const Expr& e)
    {
        const auto index = static_cast<std::int32_t>(chunk_.functions.size());
        begin_function(e.loc.valid() ? "function at line " + std::to_string(e.loc.file->line_column(e.loc.offset).line)
                                     : std::string("function"),
                       static_cast<int>(e.operands.size()));
        proto().loose = e.int_value != 0;
        for (const core::ExprPtr& parameter : e.operands) {
            if (parameter->kind != Expr::Kind::Variable) {
                throw Error(parameter->loc, "a parameter must be a variable, but this is " + core::format_expr(*parameter) +
                                                " (with fun ($params), each element's action must be @var(...))");
            }
            for (const Local& other : current().scopes.back()) {
                if (other.name == parameter->name) {
                    throw Error(parameter->loc, "two parameters are called '" + shown(parameter->name) + "'");
                }
            }
            declare(*parameter);  // the caller puts the arguments into slots 0 .. arity-1
        }
        // A captured parameter moves from its plain slot into a cell.
        for (const Local& parameter : std::vector<Local>(current().scopes.back())) {
            if (!parameter.boxed) continue;
            emit(OpCode::LoadLocal, e.loc, parameter.slot);
            emit(OpCode::NewCell, e.loc, parameter.slot);
        }
        // Python-style locals (@local) exist from the start of the function, as nil.
        for (const Expr* local : function_locals(e)) {
            emit_constant(Value::nil(), local->loc);
            Local slot = declare(*local);
            emit(slot.boxed ? OpCode::NewCell : OpCode::StoreLocal, local->loc, slot.slot);
        }
        statements(e.body);
        emit_constant(Value::nil(), e.loc);  // falling off the end returns nil
        emit(OpCode::Return, e.loc);
        functions_.pop_back();
        emit(OpCode::MakeClosure, e.loc, index);
    }

    void binary(const Expr& e)
    {
        using core::BinaryOp;
        if (e.binary_op == BinaryOp::And || e.binary_op == BinaryOp::Or) {
            short_circuit(e);
            return;
        }
        expression(*e.operands[0]);
        expression(*e.operands[1]);
        OpCode op = OpCode::Add;
        switch (e.binary_op) {
        case BinaryOp::Add: op = OpCode::Add; break;
        case BinaryOp::Sub: op = OpCode::Sub; break;
        case BinaryOp::Mul: op = OpCode::Mul; break;
        case BinaryOp::Div: op = OpCode::Div; break;
        case BinaryOp::Mod: op = OpCode::Mod; break;
        case BinaryOp::Equal: op = OpCode::Equal; break;
        case BinaryOp::NotEqual: op = OpCode::NotEqual; break;
        case BinaryOp::Less: op = OpCode::Less; break;
        case BinaryOp::LessEqual: op = OpCode::LessEqual; break;
        case BinaryOp::Greater: op = OpCode::Greater; break;
        case BinaryOp::GreaterEqual: op = OpCode::GreaterEqual; break;
        case BinaryOp::And:
        case BinaryOp::Or: break;
        }
        emit(op, e.loc);
    }

    //  a && b:   <a> Dup JumpIfFalse end; Pop <b> end:     (a if a is false, else b)
    //  a || b:   <a> Dup JumpIfTrue end;  Pop <b> end:     (a if a is true, else b)
    void short_circuit(const Expr& e)
    {
        expression(*e.operands[0]);
        emit(OpCode::Dup, e.loc);
        std::size_t to_end = emit(e.binary_op == core::BinaryOp::And ? OpCode::JumpIfFalse : OpCode::JumpIfTrue, e.loc);
        emit(OpCode::Pop, e.loc);
        expression(*e.operands[1]);
        patch_to_here(to_end);
    }
};

}  // namespace

Chunk compile(const core::Program& program)
{
    return Compiler(CaptureAnalysis().run(program)).run(program);
}

}  // namespace omni
