// =============================================================================
// vm/vm.hpp — the virtual machine that runs bytecode
// =============================================================================
//
// The classic fetch–decode–execute loop:
//
//     while (true) {
//         instruction = code[pc++];          // fetch
//         switch (instruction.op) { ... }    // decode and execute
//     }
//
// State: a value stack shared by all calls, a stack of *frames* (one per
// running function: its prototype, its closure, its pc and its local
// slots), and the global variables. `Call` pushes a frame, `Return` pops
// one and continues the caller where it stopped. The machine itself never
// recurses in C++, so deep recursion in the program only costs heap memory
// (it is limited, to report runaway recursion as an error).
//
// Arrays, tables, closures and cells live on a garbage-collected heap
// (vm/heap.hpp); the machine's stack, frames and globals are its roots.
//
// Runtime errors (wrong types, index out of range, division by zero,
// calling something that is not a function) throw `Error` with the source
// location the compiler recorded for the failing instruction.
#pragma once

#include "vm/bytecode.hpp"
#include "vm/heap.hpp"

#include <iosfwd>

namespace omni {

struct ExecuteOptions {
    /// Collect garbage before *every* instruction. Very slow; the tests use
    /// it to check that the VM marks all its roots.
    bool gc_stress = false;
};

/// Runs a compiled program. `getc` reads from `in`; print/write/putc write
/// to `out`. Returns the garbage collector's statistics.
HeapStats execute(const Chunk& chunk, std::istream& in, std::ostream& out, const ExecuteOptions& options = {});

}  // namespace omni
