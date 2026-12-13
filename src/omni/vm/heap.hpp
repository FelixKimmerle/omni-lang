// =============================================================================
// vm/heap.hpp — the garbage-collected heap of the virtual machine
// =============================================================================
//
// Arrays, tables, closures and cells can refer to each other in cycles: a
// table that contains itself, or a recursive function whose cell holds the
// closure that captures that very cell. Reference counting can never free
// a cycle, because each member keeps the next one alive. So these objects
// live on a heap managed by a TRACING GARBAGE COLLECTOR, the classic
// MARK AND SWEEP (McCarthy, 1960, for the first Lisp):
//
//   MARK   Start from the ROOTS, the values the program can reach directly:
//          the value stack, the local slots of every frame, the running
//          closures and the global variables. Mark every object reachable
//          from them, following references inside objects (table entries,
//          array elements, captured cells, ...). A work list (the "gray"
//          objects) replaces recursion, so long chains cannot overflow the
//          C++ stack.
//   SWEEP  Walk the list of ALL objects. Free every unmarked one: no path
//          from the roots leads to it, so the program can never use it
//          again. Unmark the survivors for the next round.
//
// Cycles are no problem: an unreachable cycle is simply never marked.
//
// WHEN. Collecting costs time proportional to the heap, so it runs only
// after enough new allocations: the threshold is twice the number of
// objects that survived the previous collection. That keeps the cost per
// allocation constant on average.
//
// SAFETY. The VM collects only between two instructions (Heap::wants_to_collect
// is checked at the top of the interpreter loop). Inside an instruction,
// C++ code may hold values in local variables the collector does not know
// about. Between instructions every value the program can reach is in a
// root.
//
// Strings stay reference-counted (std::shared_ptr): they cannot refer to
// anything, so they cannot form cycles.
#pragma once

#include "vm/value.hpp"

#include <cstddef>
#include <utility>
#include <vector>

namespace omni {

struct HeapStats {
    std::size_t allocated = 0;    // objects created in total
    std::size_t collections = 0;  // how often the collector ran
    std::size_t freed = 0;        // objects it freed
    std::size_t leaked = 0;       // manual objects never freed (see MANUAL MEMORY in vm/value.hpp)
};

class Heap {
public:
    Heap() = default;
    Heap(const Heap&) = delete;
    Heap& operator=(const Heap&) = delete;
    ~Heap();  // frees every object that is still alive

    /// Allocates a new object. Never collects (see SAFETY above).
    template <typename T, typename... Args>
    T* make(Args&&... args)
    {
        T* object = new T(std::forward<Args>(args)...);
        object->next = objects_;
        objects_ = object;
        ++live_;
        ++stats_.allocated;
        return object;
    }

    /// Has enough been allocated since the last collection? With `stress`
    /// set, the answer is always yes. The tests use that to find missing roots.
    bool wants_to_collect() const { return stress_ || live_ >= threshold_; }
    void set_stress(bool stress) { stress_ = stress; }

    /// Mark phase, step 1: the VM calls this for every root.
    void mark(const Value& value);
    /// Mark phase, step 2, and the sweep phase.
    void collect();

    const HeapStats& stats() const { return stats_; }
    /// Manual objects that are still alive and were never freed (at the
    /// end of a program: leaks the collector has not found yet).
    std::size_t unfreed_manual_objects() const;

private:
    void mark_object(GcObject* object);

    GcObject* objects_ = nullptr;   // all objects, linked through GcObject::next
    std::vector<GcObject*> gray_;   // marked, but their references are not followed yet
    std::size_t live_ = 0;
    std::size_t threshold_ = 1024;
    bool stress_ = false;
    HeapStats stats_;
};

}  // namespace omni
