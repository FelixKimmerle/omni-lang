#include "vm/heap.hpp"

#include <algorithm>

namespace omni {

// -- what each kind of object refers to -------------------------------------

void ArrayObject::trace(Heap& heap) const
{
    for (const Value& element : elements) heap.mark(element);
}

void Table::trace(Heap& heap) const
{
    for (const auto& [key, value] : entries) {
        heap.mark(key);
        heap.mark(value);
    }
}

void Closure::trace(Heap& heap) const
{
    for (Cell* cell : captures) heap.mark(Value::cell(cell));
}

void Cell::trace(Heap& heap) const { heap.mark(value); }

void PointerObject::trace(Heap& heap) const
{
    heap.mark(base);
    heap.mark(key);
}

// -- the collector -------------------------------------------------------------

Heap::~Heap()
{
    while (objects_) {
        GcObject* next = objects_->next;
        delete objects_;
        objects_ = next;
    }
}

void Heap::mark(const Value& value)
{
    if (GcObject* object = value.object()) mark_object(object);
}

void Heap::mark_object(GcObject* object)
{
    if (object->marked) return;
    object->marked = true;
    gray_.push_back(object);  // its references are followed in collect()
}

void Heap::collect()
{
    // Mark: the roots were marked by the VM before this call. Now follow
    // references until no gray object is left.
    while (!gray_.empty()) {
        GcObject* object = gray_.back();
        gray_.pop_back();
        object->trace(*this);
    }

    // Sweep: unlink and free every unmarked object, unmark the rest.
    std::size_t freed = 0;
    GcObject** link = &objects_;
    while (GcObject* object = *link) {
        if (object->marked) {
            object->marked = false;
            link = &object->next;
        } else {
            // Unreachable, yet never freed: the program lost its last
            // pointer to memory it was responsible for. A leak.
            if (object->manual && !object->freed) ++stats_.leaked;
            *link = object->next;
            delete object;
            ++freed;
        }
    }
    live_ -= freed;
    threshold_ = std::max<std::size_t>(1024, 2 * live_);
    ++stats_.collections;
    stats_.freed += freed;
}

std::size_t Heap::unfreed_manual_objects() const
{
    std::size_t count = 0;
    for (const GcObject* object = objects_; object; object = object->next) count += object->manual && !object->freed;
    return count;
}

}  // namespace omni
