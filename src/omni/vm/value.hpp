// =============================================================================
// vm/value.hpp — the values the virtual machine computes with
// =============================================================================
//
// Core is dynamically typed: a variable can hold any of
//
//     nil       "no value": missing table entries, functions without return
//     bool      true or false
//     int       a 64-bit signed integer
//     string    an immutable string
//     array     a mutable array of values (push appends)
//     table     a mutable map from keys (numbers, strings, ...) to values,
//               like Lua's tables or Python's dicts
//     function  a closure (a compiled function plus the variables it
//               captured) or a builtin such as print
//
// TRUTH. Conditions treat nil, false and 0 as false, everything else as true.
// (Lua considers 0 true; C considers it false. Core follows C here, so that
// languages like Brainfuck can test numbers directly.)
//
// SHARING. Arrays, tables and closures are objects on the VM's heap
// (vm/heap.hpp); a Value holds a pointer to them. Copying a Value copies the
// pointer, so after `var b = a;` both names refer to the same table. The
// garbage collector frees objects the program can no longer reach. Strings
// are immutable and cannot refer to other values, so they are simply
// reference-counted (std::shared_ptr).
//
// MANUAL MEMORY. Languages like C free memory explicitly. `manual(x)` marks
// an array or table as manually managed ("allocated with new"), and
// `free(x)` releases its contents. The object itself stays behind as a
// TOMBSTONE: every later use through a dangling reference is reported as
// "use after free" instead of silently reading garbage, and a second free
// as a double free. (A real C program would have undefined behaviour in
// both cases; the VM can afford to check.) The garbage collector still
// reclaims the tombstone once nothing refers to it, and it counts manual
// objects that were never freed as leaks.
//
// CELLS. A Cell is a box holding one Value. It is not visible to programs.
// The compiler puts a variable into a cell when a closure captures it, so
// that the function that declared it and the closure share one variable
// (vm/compiler.hpp explains why).
//
// POINTERS. A pointer names a PLACE that holds a value: a variable, an
// element of an array or a field of a table. The VM has no flat memory with
// numeric addresses, so a pointer is a pair
//
//     (base, key)      base = the array, table or cell; key = where in it
//
//     &a[2]   ->  (the array a, 2)        &s.x  ->  (the table s, "x")
//     &v      ->  (v's cell, 0)           the compiler puts v into a cell,
//                                          exactly as for a captured variable
//
// Reading through a pointer (*p) is base[key], writing is base[key] = value.
// For an array base, p[i] means base[key + i]: the element i places further,
// which is C's pointer indexing. Two pointers are equal when they name the
// same place, so a pointer is compared by content, like a number, although
// it lives on the heap. A pointer keeps its base alive, so it never points
// into memory the collector freed; it can still point into memory the
// program deleted, which is reported as a use after free.
#pragma once

#include "support/source.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace omni {

struct FunctionProto;  // vm/bytecode.hpp
class Heap;            // vm/heap.hpp
struct GcObject;
struct ArrayObject;
struct Table;
struct Closure;
struct Cell;
struct PointerObject;

/// A builtin function used as a value (e.g. `var p = print;`).
struct BuiltinRef {
    std::int32_t id;
};

class Value {
public:
    using Array = std::vector<Value>;

    Value() : data_(Nil{}) {}
    static Value nil() { return Value(); }
    static Value boolean(bool b) { return Value(Data(b)); }
    static Value integer(std::int64_t v) { return Value(Data(v)); }
    static Value string(std::string s) { return Value(Data(std::make_shared<const std::string>(std::move(s)))); }
    static Value builtin(std::int32_t id) { return Value(Data(BuiltinRef{id})); }
    // Heap objects are created by Heap::make; these wrap the pointer.
    static Value array(ArrayObject* array) { return Value(Data(array)); }
    static Value table(Table* table) { return Value(Data(table)); }
    static Value closure(Closure* closure) { return Value(Data(closure)); }
    static Value cell(Cell* cell) { return Value(Data(cell)); }
    static Value pointer(PointerObject* pointer) { return Value(Data(pointer)); }

    bool is_nil() const { return std::holds_alternative<Nil>(data_); }
    bool is_bool() const { return std::holds_alternative<bool>(data_); }
    bool is_int() const { return std::holds_alternative<std::int64_t>(data_); }
    bool is_string() const { return std::holds_alternative<StringRef>(data_); }
    bool is_array() const { return std::holds_alternative<ArrayObject*>(data_); }
    bool is_table() const { return std::holds_alternative<Table*>(data_); }
    bool is_closure() const { return std::holds_alternative<Closure*>(data_); }
    bool is_builtin() const { return std::holds_alternative<BuiltinRef>(data_); }
    bool is_cell() const { return std::holds_alternative<Cell*>(data_); }
    bool is_pointer() const { return std::holds_alternative<PointerObject*>(data_); }

    bool as_bool() const { return std::get<bool>(data_); }
    std::int64_t as_int() const { return std::get<std::int64_t>(data_); }
    const std::string& as_string() const { return *std::get<StringRef>(data_); }
    Array& as_array() const;
    Table& as_table() const { return *std::get<Table*>(data_); }
    Closure* as_closure() const { return std::get<Closure*>(data_); }
    std::int32_t as_builtin() const { return std::get<BuiltinRef>(data_).id; }
    Cell* as_cell() const { return std::get<Cell*>(data_); }
    PointerObject& as_pointer() const { return *std::get<PointerObject*>(data_); }
    /// The heap object this value points to, or nullptr (for the collector).
    GcObject* object() const;

    /// "nil", "bool", "int", "string", "array", "table", "function" or "pointer".
    const char* type_name() const;
    /// nil, false and 0 are false; everything else is true.
    bool truthy() const;
    /// == and !=: nil, booleans, numbers, strings and pointers by value;
    /// arrays, tables and functions by identity.
    bool equals(const Value& other) const;
    /// How `print` shows a value: 42, hello, [1, 2], {1: a, x: 3}, <function f>,
    /// &[1, 2][0] (a pointer).
    std::string to_display() const;

    /// The order of table keys: booleans, then numbers, then strings, then
    /// everything else (by address). Gives `keys` and `print` a
    /// deterministic order.
    struct KeyLess {
        bool operator()(const Value& a, const Value& b) const;
    };

private:
    struct Nil {};
    using StringRef = std::shared_ptr<const std::string>;
    using Data = std::variant<Nil, bool, std::int64_t, StringRef, ArrayObject*, Table*, Closure*, BuiltinRef, Cell*, PointerObject*>;

    explicit Value(Data data) : data_(std::move(data)) {}
    void display(std::string& out, std::vector<const void*>& open) const;
    const void* identity() const;

    Data data_;
};

/// The common part of every heap object: the collector's bookkeeping.
struct GcObject {
    GcObject* next = nullptr;  // the heap's list of all objects
    bool marked = false;
    bool manual = false;       // allocated with manual(): must be freed with free()
    bool freed = false;        // free() was called: a tombstone (see MANUAL MEMORY)
    SourceLoc freed_at;        // where, for error messages
    virtual ~GcObject() = default;
    /// Tells the heap about every value this object refers to (mark phase).
    virtual void trace(Heap& heap) const = 0;
    /// Drops the contents (for free); only arrays and tables can be freed.
    virtual void release() {}
};

struct ArrayObject : GcObject {
    Value::Array elements;
    ArrayObject(std::size_t size, const Value& initial) : elements(size, initial) {}
    void trace(Heap& heap) const override;
    void release() override { Value::Array().swap(elements); }
};

/// A table: keys are never nil, and assigning nil removes the key (as in Lua).
struct Table : GcObject {
    std::map<Value, Value, Value::KeyLess> entries;
    void trace(Heap& heap) const override;
    void release() override { entries.clear(); }
};

/// A function value: the compiled code, plus one cell per captured variable.
struct Closure : GcObject {
    const FunctionProto* function = nullptr;
    std::vector<Cell*> captures;
    void trace(Heap& heap) const override;
};

struct Cell : GcObject {
    Value value;
    explicit Cell(Value initial) : value(std::move(initial)) {}
    void trace(Heap& heap) const override;
};

/// A pointer: the place `key` in `base` (see POINTERS above). The base is an
/// array, a table or a cell; for a cell the key is 0.
struct PointerObject : GcObject {
    Value base;
    Value key;
    PointerObject(Value base_, Value key_) : base(std::move(base_)), key(std::move(key_)) {}
    void trace(Heap& heap) const override;
};

inline Value::Array& Value::as_array() const { return std::get<ArrayObject*>(data_)->elements; }

}  // namespace omni
