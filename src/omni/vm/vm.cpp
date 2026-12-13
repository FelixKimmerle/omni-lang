#include "vm/vm.hpp"

#include "vm/heap.hpp"

#include <algorithm>
#include <istream>
#include <limits>
#include <ostream>
#include <unordered_map>

namespace omni {

namespace {

constexpr std::size_t kMaxFrames = 200'000;

class Machine {
public:
    Machine(const Chunk& chunk, std::istream& in, std::ostream& out) : in_(in), out_(out)
    {
        const FunctionProto& main = *chunk.functions.front();
        frames_.push_back(Frame{&main, nullptr, 0, 0, std::vector<Value>(main.local_names.size())});
    }

    void run()
    {
        while (true) {
            if (heap_.wants_to_collect()) collect_garbage();  // only here, between instructions
            Frame& frame = frames_.back();
            const Instruction& ins = frame.function->code[frame.pc++];
            const auto a = static_cast<std::size_t>(ins.a);
            switch (ins.op) {
            case OpCode::Const: push(frame.function->constants[a]); break;
            case OpCode::LoadLocal: push(frame.locals[a]); break;
            case OpCode::StoreLocal: frame.locals[a] = pop(); break;
            case OpCode::NewCell: frame.locals[a] = Value::cell(heap_.make<Cell>(pop())); break;
            case OpCode::LoadCell: push(frame.locals[a].as_cell()->value); break;
            case OpCode::StoreCell: frame.locals[a].as_cell()->value = pop(); break;
            case OpCode::LoadCapture: push(frame.closure->captures[a]->value); break;
            case OpCode::StoreCapture: frame.closure->captures[a]->value = pop(); break;
            case OpCode::LoadGlobal: {
                auto found = globals_.find(frame.function->constants[a].as_string());
                push(found == globals_.end() ? Value::nil() : found->second);
                break;
            }
            case OpCode::StoreGlobal: globals_[frame.function->constants[a].as_string()] = pop(); break;
            case OpCode::LoadBuiltin: push(Value::builtin(ins.a)); break;
            case OpCode::Pop: pop(); break;
            case OpCode::Dup: push(stack_.back()); break;

            case OpCode::Add: add(); break;
            case OpCode::Sub:
            case OpCode::Mul:
            case OpCode::Div:
            case OpCode::Mod: arithmetic(ins.op); break;

            case OpCode::Equal: {
                Value b = pop(), a_value = pop();
                push(Value::boolean(a_value.equals(b)));
                break;
            }
            case OpCode::NotEqual: {
                Value b = pop(), a_value = pop();
                push(Value::boolean(!a_value.equals(b)));
                break;
            }
            case OpCode::Less:
            case OpCode::LessEqual:
            case OpCode::Greater:
            case OpCode::GreaterEqual: compare(ins.op); break;

            case OpCode::Negate: push(Value::integer(-int_operand(pop(), "-"))); break;
            case OpCode::Not: push(Value::boolean(!pop().truthy())); break;

            case OpCode::Jump: frame.pc = a; break;
            case OpCode::JumpIfFalse:
                if (!pop().truthy()) frame.pc = a;
                break;
            case OpCode::JumpIfTrue:
                if (pop().truthy()) frame.pc = a;
                break;

            case OpCode::IndexGet: {
                Value index = pop(), container = pop();
                push(index_get(container, index));
                break;
            }
            case OpCode::IndexSet: {
                Value value = pop(), index = pop(), container = pop();
                index_set(container, index, std::move(value));
                break;
            }
            case OpCode::AddressLocal:
                push(Value::pointer(heap_.make<PointerObject>(frame.locals[a], Value::integer(0))));
                break;
            case OpCode::AddressCapture:
                push(Value::pointer(heap_.make<PointerObject>(Value::cell(frame.closure->captures[a]), Value::integer(0))));
                break;
            case OpCode::AddressIndex: {
                Value index = pop(), container = pop();
                push(address_of(container, index));
                break;
            }
            case OpCode::Load: {
                Value pointer = pop();
                push(load(pointer));
                break;
            }
            case OpCode::Store: {
                Value value = pop(), pointer = pop();
                store(pointer, std::move(value));
                break;
            }
            case OpCode::CallBuiltin: call_builtin(static_cast<Builtin>(ins.a), ins.b); break;
            case OpCode::MakeClosure: make_closure(*chunk_function(ins.a)); break;
            case OpCode::Call: call(ins.a); break;  // may push a frame: `frame` is invalid afterwards
            case OpCode::Return: {
                Value result = pop();
                stack_.resize(frames_.back().stack_base);
                frames_.pop_back();
                push(std::move(result));
                break;
            }
            case OpCode::Halt: out_.flush(); return;
            }
        }
    }

    void set_chunk(const Chunk& chunk) { chunk_ = &chunk; }
    Heap& heap() { return heap_; }

private:
    /// One running function call.
    struct Frame {
        const FunctionProto* function;
        Closure* closure;                  // nullptr for the main program
        std::size_t pc;
        std::size_t stack_base;            // the stack height when the call was made
        std::vector<Value> locals;
    };

    const Chunk* chunk_ = nullptr;
    std::istream& in_;
    std::ostream& out_;
    std::vector<Value> stack_;
    std::vector<Frame> frames_;
    std::unordered_map<std::string, Value> globals_;
    Heap heap_;

    /// The roots: everything the program can reach without following a
    /// reference stored inside another object (see vm/heap.hpp).
    void collect_garbage()
    {
        for (const Value& value : stack_) heap_.mark(value);
        for (const Frame& frame : frames_) {
            for (const Value& local : frame.locals) heap_.mark(local);
            if (frame.closure) heap_.mark(Value::closure(frame.closure));
        }
        for (const auto& [name, value] : globals_) heap_.mark(value);
        heap_.collect();
    }

    const FunctionProto* chunk_function(std::int32_t index) const
    {
        return chunk_->functions[static_cast<std::size_t>(index)].get();
    }

    /// The source location of the instruction being executed.
    SourceLoc here() const
    {
        const Frame& frame = frames_.back();
        return frame.function->locations[frame.pc - 1];
    }

    [[noreturn]] void fail(const std::string& message) const { throw Error(here(), "runtime error: " + message); }

    /// Every access to an array or table goes through this check: a freed
    /// object is a tombstone, and touching it is the classic C bug.
    void check_alive(const Value& v) const
    {
        const GcObject* object = v.is_pointer() ? v.as_pointer().base.object() : v.object();
        if (object && object->freed) {
            fail("use after free: this memory was deleted at " + object->freed_at.to_string());
        }
    }

    void push(Value v) { stack_.push_back(std::move(v)); }
    Value pop()
    {
        Value v = std::move(stack_.back());
        stack_.pop_back();
        return v;
    }

    std::int64_t int_operand(const Value& v, const char* what) const
    {
        if (!v.is_int()) fail(std::string("'") + what + "' needs a number, got " + v.type_name());
        return v.as_int();
    }

    // -- functions ----------------------------------------------------------------

    /// Collects the cells the new closure captures: from the slots of the
    /// running function, or from the running closure's own captures.
    void make_closure(const FunctionProto& function)
    {
        Closure* closure = heap_.make<Closure>();
        closure->function = &function;
        const Frame& frame = frames_.back();
        for (const Capture& capture : function.captures) {
            const auto index = static_cast<std::size_t>(capture.index);
            closure->captures.push_back(capture.from_local ? frame.locals[index].as_cell() : frame.closure->captures[index]);
        }
        push(Value::closure(closure));
    }

    /// The stack holds the function, then `count` arguments.
    void call(int count)
    {
        const std::size_t base = stack_.size() - static_cast<std::size_t>(count) - 1;
        const Value callee = stack_[base];
        if (callee.is_builtin()) {
            const auto builtin = static_cast<Builtin>(callee.as_builtin());
            const BuiltinInfo* info = find_builtin(builtin_name(builtin));
            if (info->arity >= 0 && info->arity != count) {
                fail(std::string(info->name) + " expects " + std::to_string(info->arity) + " argument(s), got " +
                     std::to_string(count));
            }
            call_builtin(builtin, count);  // pops the arguments, pushes the result
            Value result = pop();
            stack_.resize(base);
            push(std::move(result));
            return;
        }
        if (!callee.is_closure()) fail(std::string("cannot call a value of type ") + callee.type_name());
        Closure* closure = callee.as_closure();
        const FunctionProto& function = *closure->function;
        if (function.arity != count && !function.loose) {
            fail("the " + function.name + " expects " + std::to_string(function.arity) + " argument(s), got " +
                 std::to_string(count));
        }
        if (frames_.size() >= kMaxFrames) fail("stack overflow: too many nested calls (endless recursion?)");

        // Missing arguments of a loose function stay nil; extra ones are dropped.
        Frame frame{&function, closure, 0, base, std::vector<Value>(function.local_names.size())};
        for (int i = 0; i < std::min(count, function.arity); ++i) {
            frame.locals[static_cast<std::size_t>(i)] = std::move(stack_[base + 1 + static_cast<std::size_t>(i)]);
        }
        stack_.resize(base);
        frames_.push_back(std::move(frame));
    }

    // -- operators ----------------------------------------------------------------

    /// + adds numbers, and joins strings: if either side is a string, both
    /// are converted to text ("x = " + 3 gives "x = 3").
    void add()
    {
        Value b = pop(), a = pop();
        if (a.is_int() && b.is_int()) {
            push(Value::integer(a.as_int() + b.as_int()));
        } else if (a.is_string() || b.is_string()) {
            push(Value::string(a.to_display() + b.to_display()));
        } else {
            fail(std::string("cannot add ") + a.type_name() + " and " + b.type_name());
        }
    }

    void arithmetic(OpCode op)
    {
        const char* symbol = op == OpCode::Sub ? "-" : op == OpCode::Mul ? "*" : op == OpCode::Div ? "/" : "%";
        std::int64_t b = int_operand(pop(), symbol);
        std::int64_t a = int_operand(pop(), symbol);
        switch (op) {
        case OpCode::Sub: push(Value::integer(a - b)); return;
        case OpCode::Mul: push(Value::integer(a * b)); return;
        case OpCode::Div:
        case OpCode::Mod:
            if (b == 0) fail("division by zero");
            // C++ semantics: division truncates towards zero, and the
            // remainder has the sign of the dividend (-7 % 3 == -1).
            push(Value::integer(op == OpCode::Div ? a / b : a % b));
            return;
        default: return;
        }
    }

    void compare(OpCode op)
    {
        Value right = pop(), left = pop();
        bool result = false;
        if (left.is_string() && right.is_string()) {
            int c = left.as_string().compare(right.as_string());
            result = op == OpCode::Less ? c < 0 : op == OpCode::LessEqual ? c <= 0 : op == OpCode::Greater ? c > 0 : c >= 0;
        } else {
            std::int64_t a = int_operand(left, "comparison");
            std::int64_t b = int_operand(right, "comparison");
            result = op == OpCode::Less ? a < b : op == OpCode::LessEqual ? a <= b : op == OpCode::Greater ? a > b : a >= b;
        }
        push(Value::boolean(result));
    }

    // -- arrays and tables --------------------------------------------------------

    Value& array_element(const Value& array, const Value& index)
    {
        std::int64_t i = int_operand(index, "[]");
        Value::Array& elements = array.as_array();
        if (i < 0 || i >= static_cast<std::int64_t>(elements.size())) {
            fail("index " + std::to_string(i) + " is out of range (the array has " + std::to_string(elements.size()) +
                 " elements)");
        }
        return elements[static_cast<std::size_t>(i)];
    }

    // -- pointers -------------------------------------------------------------------
    //
    // A pointer is (base, key), see POINTERS in vm/value.hpp. These four
    // functions are the whole of pointer semantics.

    /// &container[index]. For a pointer, &p[i] is i places further: (base, key + i).
    Value address_of(const Value& container, const Value& index)
    {
        check_alive(container);
        if (container.is_pointer()) {
            const PointerObject& p = deref_check(container);
            const std::int64_t i = offset(p, index);
            if (!p.base.is_array()) return container;  // &p[0] is p (pointers are values: share it)
            array_element(p.base, Value::integer(i));
            return Value::pointer(heap_.make<PointerObject>(p.base, Value::integer(i)));
        }
        if (container.is_array()) {
            array_element(container, index);  // check the index now, so that a pointer always names an element
            return Value::pointer(heap_.make<PointerObject>(container, index));
        }
        if (container.is_table()) {
            if (index.is_nil()) fail("a table key cannot be nil");
            return Value::pointer(heap_.make<PointerObject>(container, index));
        }
        fail(container.is_nil() ? std::string("cannot index nil (a null pointer?)")
                                : std::string("only arrays, tables and pointers can be indexed, this is ") + container.type_name());
    }

    /// The key i places after p's key: only pointers into arrays can move.
    std::int64_t offset(const PointerObject& p, const Value& index)
    {
        std::int64_t i = int_operand(index, "pointer indexing");
        if (i == 0) return p.key.is_int() ? p.key.as_int() : 0;
        if (!p.base.is_array()) {
            fail("only a pointer into an array can be indexed with a number other than 0; this one points to " +
                 std::string(p.base.is_cell() ? "a variable" : "a field"));
        }
        return p.key.as_int() + i;
    }

    /// *pointer
    Value load(const Value& pointer)
    {
        const PointerObject& p = deref_check(pointer);
        if (p.base.is_cell()) return p.base.as_cell()->value;
        return index_get(p.base, p.key);
    }

    /// *pointer = value
    void store(const Value& pointer, Value value)
    {
        const PointerObject& p = deref_check(pointer);
        if (p.base.is_cell()) {
            p.base.as_cell()->value = std::move(value);
        } else {
            index_set(p.base, p.key, std::move(value));
        }
    }

    const PointerObject& deref_check(const Value& pointer) const
    {
        if (pointer.is_nil()) fail("cannot dereference nil (a null pointer)");
        if (!pointer.is_pointer()) fail(std::string("only pointers can be dereferenced, this is ") + pointer.type_name());
        check_alive(pointer);
        return pointer.as_pointer();
    }

    /// p[i] reads *(p + i), and so does p[i] = v.
    Value through_pointer(const Value& pointer, const Value& index)
    {
        const PointerObject& p = deref_check(pointer);
        if (p.base.is_cell()) {
            offset(p, index);  // only [0] is allowed
            return p.base.as_cell()->value;
        }
        if (!p.base.is_array()) {
            offset(p, index);
            return index_get(p.base, p.key);
        }
        return array_element(p.base, Value::integer(offset(p, index)));
    }

    Value index_get(const Value& container, const Value& index)
    {
        check_alive(container);
        if (container.is_pointer()) return through_pointer(container, index);
        if (container.is_array()) return array_element(container, index);
        if (container.is_table()) {
            const auto& entries = container.as_table().entries;
            auto found = entries.find(index);
            return found == entries.end() ? Value::nil() : found->second;  // a missing key reads as nil
        }
        fail(container.is_nil() ? std::string("cannot index nil (a null pointer?)")
                                : std::string("only arrays and tables can be indexed, this is ") + container.type_name());
    }

    void index_set(const Value& container, const Value& index, Value value)
    {
        check_alive(container);
        if (container.is_pointer()) {
            store(address_of(container, index), std::move(value));
        } else if (container.is_array()) {
            array_element(container, index) = std::move(value);
        } else if (container.is_table()) {
            if (index.is_nil()) fail("a table key cannot be nil");
            auto& entries = container.as_table().entries;
            if (value.is_nil()) {
                entries.erase(index);  // as in Lua: storing nil removes the key
            } else {
                entries[index] = std::move(value);
            }
        } else {
            fail(std::string("only arrays and tables can be indexed, this is ") + container.type_name());
        }
    }

    // -- manual memory --------------------------------------------------------------

    void free_object(const Value& v)
    {
        if (v.is_nil()) return;  // like free(NULL) and delete nullptr in C and C++
        if (v.is_pointer()) {
            // delete p frees the block p points to; p must point to its start.
            const PointerObject& p = v.as_pointer();
            if (p.base.is_cell()) fail("delete needs a pointer returned by new, this one points to a variable");
            if (p.base.is_table()) fail("delete needs a pointer returned by new, this one points to a field");
            if (!p.key.equals(Value::integer(0))) {
                fail("delete needs a pointer returned by new, this one points into the middle of an array");
            }
            free_object(p.base);
            return;
        }
        GcObject* object = v.object();
        if (!object || !object->manual) {
            fail(std::string("delete needs memory allocated with new, this ") + v.type_name() + " was not");
        }
        if (object->freed) fail("double delete: this memory was already deleted at " + object->freed_at.to_string());
        object->release();
        object->freed = true;
        object->freed_at = here();
    }

    /// The copy of a struct value (see Builtin::Copy). Struct values never
    /// form cycles (a struct cannot contain itself by value), so plain
    /// recursion is fine.
    Value copy_value(const Value& v)
    {
        if (!v.is_table() || v.object()->manual) return v;
        check_alive(v);
        Table* copy = heap_.make<Table>();
        for (const auto& [key, value] : v.as_table().entries) copy->entries[key] = copy_value(value);
        return Value::table(copy);
    }

    // -- builtins -----------------------------------------------------------------

    void call_builtin(Builtin builtin, int count)
    {
        // The arguments are the top `count` values, the first one deepest.
        std::vector<Value> args(stack_.end() - count, stack_.end());
        stack_.resize(stack_.size() - static_cast<std::size_t>(count));
        // Using freed memory is an error, but some builtins only handle the
        // pointer itself: free reports a double free, copy copies the
        // pointer, and printing shows <deleted>.
        const bool handles_pointer = builtin == Builtin::Free || builtin == Builtin::Copy || builtin == Builtin::Print ||
                                     builtin == Builtin::Write || builtin == Builtin::Str || builtin == Builtin::Type;
        if (!handles_pointer) {
            for (const Value& arg : args) check_alive(arg);
        }
        Value result;
        switch (builtin) {
        case Builtin::Print:
            for (std::size_t i = 0; i < args.size(); ++i) out_ << (i ? " " : "") << args[i].to_display();
            out_ << '\n';
            break;
        case Builtin::Write:
            for (const Value& v : args) out_ << v.to_display();
            break;
        case Builtin::Putc:
            out_.put(static_cast<char>(int_operand(args[0], "putc") & 0xff));
            break;
        case Builtin::Getc: {
            int c = in_.get();
            result = Value::integer(c == std::char_traits<char>::eof() ? -1 : c);
            break;
        }
        case Builtin::Array: {
            std::int64_t size = int_operand(args[0], "array");
            if (size < 0 || size > 100'000'000) fail("invalid array size " + std::to_string(size));
            result = Value::array(heap_.make<ArrayObject>(static_cast<std::size_t>(size), args[1]));
            break;
        }
        case Builtin::List:
            result = Value::array(heap_.make<ArrayObject>(0, Value::nil()));
            result.as_array() = std::move(args);
            break;
        case Builtin::Push:
            if (!args[0].is_array()) fail(std::string("push needs an array, got ") + args[0].type_name());
            args[0].as_array().push_back(args[1]);
            break;
        case Builtin::Len:
            if (args[0].is_pointer() && args[0].as_pointer().base.is_array()) {
                // The elements from the pointer to the end of its array.
                const PointerObject& p = args[0].as_pointer();
                result = Value::integer(static_cast<std::int64_t>(p.base.as_array().size()) - p.key.as_int());
            } else if (args[0].is_array()) {
                result = Value::integer(static_cast<std::int64_t>(args[0].as_array().size()));
            } else if (args[0].is_string()) {
                result = Value::integer(static_cast<std::int64_t>(args[0].as_string().size()));
            } else if (args[0].is_table()) {
                // Lua's "border": count 1, 2, 3, ... while the key is present.
                const auto& entries = args[0].as_table().entries;
                std::int64_t n = 0;
                while (entries.count(Value::integer(n + 1))) ++n;
                result = Value::integer(n);
            } else {
                fail(std::string("len needs an array, a string or a table, got ") + args[0].type_name());
            }
            break;
        case Builtin::Pow: {
            std::int64_t base = int_operand(args[0], "pow");
            std::int64_t exponent = int_operand(args[1], "pow");
            if (exponent < 0) fail("pow needs a non-negative exponent");
            // Square-and-multiply: O(log exponent) multiplications. Overflow
            // wraps around like all integer arithmetic in this VM.
            std::uint64_t value = 1;
            std::uint64_t square = static_cast<std::uint64_t>(base);
            for (auto e = static_cast<std::uint64_t>(exponent); e > 0; e >>= 1) {
                if (e & 1) value *= square;
                square *= square;
            }
            result = Value::integer(static_cast<std::int64_t>(value));
            break;
        }
        case Builtin::Table:
            result = Value::table(heap_.make<Table>());
            break;
        case Builtin::Keys: {
            if (!args[0].is_table()) fail(std::string("keys needs a table, got ") + args[0].type_name());
            const auto& entries = args[0].as_table().entries;
            result = Value::array(heap_.make<ArrayObject>(entries.size(), Value::nil()));
            std::size_t i = 0;
            for (const auto& entry : entries) result.as_array()[i++] = entry.first;
            break;
        }
        case Builtin::Str:
            result = Value::string(args[0].to_display());
            break;
        case Builtin::Type:
            result = Value::string(args[0].type_name());
            break;
        case Builtin::Error:
            fail(args[0].to_display());
        case Builtin::Manual:
            if (!args[0].is_array() && !args[0].is_table()) {
                fail(std::string("manual needs an array or a table, got ") + args[0].type_name());
            }
            args[0].object()->manual = true;
            result = args[0];
            break;
        case Builtin::Free:
            free_object(args[0]);
            break;
        case Builtin::Copy:
            result = copy_value(args[0]);
            break;
        }
        push(std::move(result));
    }
};

}  // namespace

HeapStats execute(const Chunk& chunk, std::istream& in, std::ostream& out, const ExecuteOptions& options)
{
    Machine machine(chunk, in, out);
    machine.set_chunk(chunk);
    machine.heap().set_stress(options.gc_stress);
    machine.run();
    HeapStats stats = machine.heap().stats();
    stats.leaked += machine.heap().unfreed_manual_objects();  // still allocated at the end: leaks too
    return stats;
}

}  // namespace omni
