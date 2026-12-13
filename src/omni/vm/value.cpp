#include "vm/value.hpp"

#include "vm/bytecode.hpp"

#include <algorithm>

namespace omni {

GcObject* Value::object() const
{
    if (is_array()) return std::get<ArrayObject*>(data_);
    if (is_table()) return std::get<Table*>(data_);
    if (is_closure()) return std::get<Closure*>(data_);
    if (is_cell()) return std::get<Cell*>(data_);
    if (is_pointer()) return std::get<PointerObject*>(data_);
    return nullptr;
}

const char* Value::type_name() const
{
    if (is_nil()) return "nil";
    if (is_bool()) return "bool";
    if (is_int()) return "int";
    if (is_string()) return "string";
    if (is_array()) return "array";
    if (is_table()) return "table";
    if (is_cell()) return "cell";
    if (is_pointer()) return "pointer";
    return "function";
}

bool Value::truthy() const
{
    if (is_nil()) return false;
    if (is_bool()) return as_bool();
    if (is_int()) return as_int() != 0;
    return true;
}

/// The address of a heap object, or nullptr for values compared by content.
const void* Value::identity() const { return object(); }

bool Value::equals(const Value& other) const
{
    if (data_.index() != other.data_.index()) return false;
    if (is_nil()) return true;
    if (is_bool()) return as_bool() == other.as_bool();
    if (is_int()) return as_int() == other.as_int();
    if (is_string()) return as_string() == other.as_string();
    if (is_builtin()) return as_builtin() == other.as_builtin();
    if (is_pointer()) {  // the same place: the same base, and an equal key
        const PointerObject& a = as_pointer();
        const PointerObject& b = other.as_pointer();
        return a.base.identity() == b.base.identity() && a.key.equals(b.key);
    }
    return identity() == other.identity();
}

bool Value::KeyLess::operator()(const Value& a, const Value& b) const
{
    if (a.data_.index() != b.data_.index()) return a.data_.index() < b.data_.index();
    if (a.is_bool()) return a.as_bool() < b.as_bool();
    if (a.is_int()) return a.as_int() < b.as_int();
    if (a.is_string()) return a.as_string() < b.as_string();
    if (a.is_builtin()) return a.as_builtin() < b.as_builtin();
    if (a.is_pointer()) {  // by place, consistent with equals
        const PointerObject& p = a.as_pointer();
        const PointerObject& q = b.as_pointer();
        if (p.base.identity() != q.base.identity()) return std::less<const void*>()(p.base.identity(), q.base.identity());
        return KeyLess()(p.key, q.key);
    }
    return std::less<const void*>()(a.identity(), b.identity());
}

std::string Value::to_display() const
{
    std::string out;
    std::vector<const void*> open;
    display(out, open);
    return out;
}

/// `open` holds the arrays and tables being printed right now: meeting one
/// of them again means the structure contains itself, and we print "..."
/// instead of recursing forever.
void Value::display(std::string& out, std::vector<const void*>& open) const
{
    if (is_nil()) {
        out += "nil";
    } else if (is_bool()) {
        out += as_bool() ? "true" : "false";
    } else if (is_int()) {
        out += std::to_string(as_int());
    } else if (is_string()) {
        out += as_string();
    } else if (is_closure()) {
        out += "<function " + as_closure()->function->name + ">";
    } else if (is_builtin()) {
        out += "<builtin " + std::string(builtin_name(static_cast<Builtin>(as_builtin()))) + ">";
    } else if (is_cell()) {
        out += "<cell>";
    } else if (is_pointer()) {
        // Shown as the C expression for the place: &[0, 10, 20][1] is element
        // 1 of that array, &{x: 1, y: 2}.x a field, &(variable: 5) a variable.
        const PointerObject& p = as_pointer();
        if (p.base.object()->freed) {
            out += "<dangling pointer>";
        } else if (p.base.is_cell()) {
            out += "&(variable: ";
            p.base.as_cell()->value.display(out, open);
            out += ")";
        } else {
            out += "&";
            p.base.display(out, open);
            if (p.base.is_table() && p.key.is_string()) {
                out += "." + p.key.as_string();
            } else {
                out += "[";
                p.key.display(out, open);
                out += "]";
            }
        }
    } else if (object()->freed) {
        out += "<deleted>";
    } else if (std::find(open.begin(), open.end(), identity()) != open.end()) {
        out += "...";
    } else {
        open.push_back(identity());
        if (is_array()) {
            out += "[";
            const Array& elements = as_array();
            for (std::size_t i = 0; i < elements.size(); ++i) {
                if (i) out += ", ";
                elements[i].display(out, open);
            }
            out += "]";
        } else {
            out += "{";
            bool first = true;
            for (const auto& [key, value] : as_table().entries) {
                if (!first) out += ", ";
                first = false;
                key.display(out, open);
                out += ": ";
                value.display(out, open);
            }
            out += "}";
        }
        open.pop_back();
    }
}

}  // namespace omni
