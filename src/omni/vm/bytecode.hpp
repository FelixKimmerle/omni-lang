// =============================================================================
// vm/bytecode.hpp — the instruction set of the virtual machine
// =============================================================================
//
// The VM is a *stack machine*: instructions take their operands from the top
// of a value stack and push their result back. For example `x = a + 2 * b`
// becomes
//
//     LoadLocal  a          stack: a
//     Const      2          stack: a 2
//     LoadLocal  b          stack: a 2 b
//     Mul                   stack: a (2*b)
//     Add                   stack: (a+2*b)
//     StoreLocal x          stack: (empty)
//
// Stack code is easy to generate from a tree: compile the operands, then
// emit the operator (a post-order walk). Variables live in numbered *local
// slots*; the compiler maps each name to a slot, so the VM never looks up a
// name at run time (except for globals). Control flow uses jumps to
// instruction indices.
//
// FUNCTIONS. Every `fun` in the program becomes a FunctionProto: its own
// code, constants and local slots. A Chunk is the list of all of them;
// function 0 is the main program. At run time `MakeClosure f` turns
// prototype f into a value, a Closure, by collecting the cells of the
// variables it captures. `Call n` runs it in a fresh *frame* (its own pc
// and locals), and `Return` goes back to the caller's frame.
//
// VARIABLES live in one of four places, each with a load and a store:
//
//     LoadLocal/StoreLocal      a slot of the current frame
//     LoadCell/StoreCell        a slot holding a Cell: a local captured by a closure
//     LoadCapture/StoreCapture  a cell captured by the running closure
//     LoadGlobal/StoreGlobal    a global variable, by name (only via @global)
//
// Every instruction records the source location it came from, for
// runtime error messages.
#pragma once

#include "support/source.hpp"
#include "vm/value.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace omni {

enum class OpCode : std::uint8_t {
    Const,         // push constants[a]
    LoadLocal,     // push locals[a]
    StoreLocal,    // locals[a] = pop()
    NewCell,       // locals[a] = a new cell holding pop()
    LoadCell,      // push the value in the cell locals[a]
    StoreCell,     // the cell locals[a] = pop()
    LoadCapture,   // push the value in captured cell a of the running closure
    StoreCapture,  // captured cell a of the running closure = pop()
    LoadGlobal,    // push the global named constants[a] (nil if never assigned)
    StoreGlobal,   // the global named constants[a] = pop()
    LoadBuiltin,   // push builtin a as a function value
    Pop,           // discard the top value
    Dup,           // push a copy of the top value
    Add, Sub, Mul, Div, Mod,                          // pop b, pop a, push a op b
    Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual,  // push true or false
    Negate,        // push -pop()
    Not,           // push !truthy(pop())
    Jump,          // pc = a
    JumpIfFalse,   // if pop() is not truthy: pc = a
    JumpIfTrue,    // if pop() is truthy: pc = a
    IndexGet,      // pop index, pop container, push container[index]
    IndexSet,      // pop value, pop index, pop container, container[index] = value
    // Pointers (see POINTERS in vm/value.hpp).
    AddressLocal,    // push a pointer to the variable in the cell locals[a]
    AddressCapture,  // push a pointer to captured cell a of the running closure
    AddressIndex,    // pop index, pop container, push a pointer to container[index]
    Load,            // pop a pointer, push the value it points to (*p)
    Store,           // pop value, pop pointer, *pointer = value
    CallBuiltin,   // call builtin a with b arguments (popped), push its result
    MakeClosure,   // push a closure of function a
    Call,          // call the function below the top a arguments; push its result
    Return,        // return pop() to the caller
    Halt,          // stop the program
};

struct Instruction {
    OpCode op;
    std::int32_t a = 0;
    std::int32_t b = 0;
};

/// Functions every language can use from its templates.
enum class Builtin : std::int32_t {
    Print,  // print(x, ...)  writes the values separated by spaces, then a newline
    Write,  // write(x, ...)  writes the values without separators or newline
    Putc,   // putc(c)        writes one byte
    Getc,   // getc()         reads one byte from the input, -1 at the end
    Array,  // array(n, v)    a new array of n elements, all v
    List,   // list(x, ...)   a new array holding the arguments
    Push,   // push(a, v)     appends v to the array a (arrays grow, like Python lists)
    Len,    // len(x)         length of an array or string; for a table the
            //                number of keys 1, 2, 3, ... present without a gap
    Pow,    // pow(a, b)      a to the power b (b >= 0)
    Table,  // table()        a new, empty table
    Keys,   // keys(t)        an array of the keys of table t, in key order
    Str,    // str(x)         x as a string, as print would show it
    Type,   // type(x)        the type of x as a string ("int", "table", ...)
    Error,  // error(message) stops the program with a runtime error
    Manual, // manual(x)      marks the array or table x as manually managed, returns x
    Free,   // free(x)        frees a manual array or table (nil: nothing happens)
    Copy,   // copy(x)        a copy of a struct value: a table not created by manual() is
            //                copied, with the same rule for its fields; anything else
            //                (numbers, arrays, manual objects = pointers) is returned as is
};

struct BuiltinInfo {
    std::string_view name;
    Builtin id;
    int arity;  // -1: any number
};

/// Looks up a builtin by name; nullptr if there is none.
const BuiltinInfo* find_builtin(std::string_view name);
std::string_view builtin_name(Builtin id);
const char* opcode_name(OpCode op);

/// How MakeClosure finds a captured cell: in a local slot of the function
/// that creates the closure, or among that function's own captures.
struct Capture {
    bool from_local;
    int index;
    std::string name;  // for the disassembly
};

struct FunctionProto {
    std::string name;  // for messages: "main", or where the `fun` was written
    int arity = 0;     // parameters are the first `arity` local slots
    bool loose = false;  // `fun loose`: missing arguments are nil, extra ones are dropped
    std::vector<Instruction> code;
    std::vector<Value> constants;
    std::vector<SourceLoc> locations;      // locations[i] belongs to code[i]
    std::vector<std::string> local_names;  // slot -> name, for the disassembly
    std::vector<Capture> captures;
};

struct Chunk {
    /// Function 0 is the main program. Prototypes are never moved (unique_ptr),
    /// because closures point to them.
    std::vector<std::unique_ptr<FunctionProto>> functions;

    /// A readable listing of the code (for --dump-bytecode).
    std::string disassemble() const;
};

}  // namespace omni
