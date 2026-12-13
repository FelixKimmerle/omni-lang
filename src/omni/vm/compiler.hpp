// =============================================================================
// vm/compiler.hpp — compiling Core to bytecode
// =============================================================================
//
// The compiler walks the Core tree recursively. Its jobs:
//
// 1. RESOLVE VARIABLES. Core has block scoping: `var x` is visible from its
//    declaration to the end of the enclosing block, and an inner `var x`
//    hides an outer one. We keep a stack of scopes (name -> slot); a lookup
//    searches from the innermost scope outwards. Every declaration gets its
//    own slot in the frame of its function. Using an undeclared variable is
//    a compile-time error, unless the variable came from @global (then it
//    means a global variable, looked up by name at run time).
//
// 2. TURN STRUCTURED CONTROL FLOW INTO JUMPS. For example
//
//        while (cond) { body }          if (cond) { a } else { b }
//
//    becomes                            becomes
//
//        start: <cond>                      <cond>
//               JumpIfFalse end                 JumpIfFalse else
//               <body>                          <a>
//               Jump start                      Jump end
//        end:                               else: <b>
//                                           end:
//
//    The target of a forward jump is not known when the jump is emitted,
//    so we emit it with a placeholder and *patch* it later ("backpatching").
//    `break` is a forward jump to the end of the loop.
//
// 3. COMPILE FUNCTIONS AND CLOSURES. Each `fun` becomes its own prototype
//    (vm/bytecode.hpp). The interesting part is variables that a function
//    uses from *outside*:
//
//        var make_counter = fun () {
//            var count = 0;
//            return fun () { count = count + 1; return count; };
//        };
//
//    The inner function still needs `count` after make_counter has returned
//    and its frame is gone. So `count` cannot live in the frame. It lives
//    in a CELL, a small heap box. The frame's slot holds the cell, and every
//    closure created there keeps a pointer to the same cell. Both see every
//    assignment, and the cell lives as long as somebody refers to it.
//
//    Boxing every variable would work but costs an allocation per `var`. So
//    a first pass, the CAPTURE ANALYSIS, walks the program with the same
//    scoping rules and marks exactly the declarations that some inner
//    function refers to. Only those are boxed (NewCell, LoadCell,
//    StoreCell). Inside the inner function, a captured variable is accessed
//    by its index in the closure's capture list (LoadCapture, StoreCapture).
//    Through several levels of functions, each level captures from the one
//    around it.
//
//    A `var` executed again creates a new cell. In a loop, every iteration
//    therefore gets its own variable, which is what closures created in the
//    loop expect. (Lua's compiler reaches the same result differently, with
//    "upvalues" that stay on the stack until their scope ends. Boxing is
//    simpler to follow. *Crafting Interpreters*, chapter 25, compares both.)
//
// && and || short-circuit and return the operand that decided the result.
#pragma once

#include "core/core_ast.hpp"
#include "vm/bytecode.hpp"

namespace omni {

/// Throws `Error` for undeclared variables, unknown builtins, wrong argument
/// counts, misplaced return/break; the location points into the user's program.
Chunk compile(const core::Program& program);

}  // namespace omni
