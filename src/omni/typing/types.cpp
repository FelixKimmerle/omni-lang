#include "typing/types.hpp"

namespace omni {

TypeId TypeStore::fresh()
{
    nodes_.push_back(Node{});
    return static_cast<TypeId>(nodes_.size() - 1);
}

TypeId TypeStore::constructor(std::string name, std::vector<TypeId> arguments, bool arrow)
{
    Node node;
    node.is_variable = false;
    node.name = std::move(name);
    node.arguments = std::move(arguments);
    node.arrow = arrow;
    nodes_.push_back(std::move(node));
    return static_cast<TypeId>(nodes_.size() - 1);
}

TypeId TypeStore::find(TypeId t)
{
    // First walk to the end of the chain ...
    TypeId root = t;
    while (nodes_[static_cast<std::size_t>(root)].is_variable && nodes_[static_cast<std::size_t>(root)].parent >= 0) {
        root = nodes_[static_cast<std::size_t>(root)].parent;
    }
    // ... then let every variable on the way point straight at it (path compression).
    while (t != root) {
        Node& node = nodes_[static_cast<std::size_t>(t)];
        TypeId next = node.parent;
        node.parent = root;
        t = next;
    }
    return root;
}

bool TypeStore::occurs(TypeId variable, TypeId t)
{
    t = find(t);
    if (t == variable) return true;
    // Copy the arguments: find() may modify nodes_, but never resizes it,
    // so a reference would stay valid too. The copy just keeps this obvious.
    std::vector<TypeId> arguments = nodes_[static_cast<std::size_t>(t)].arguments;
    for (TypeId argument : arguments) {
        if (occurs(variable, argument)) return true;
    }
    return false;
}

bool TypeStore::unify(TypeId a, TypeId b, Mismatch& why)
{
    a = find(a);
    b = find(b);
    if (a == b) return true;
    Node& left = nodes_[static_cast<std::size_t>(a)];
    Node& right = nodes_[static_cast<std::size_t>(b)];

    if (left.is_variable || right.is_variable) {
        TypeId variable = left.is_variable ? a : b;
        TypeId other = left.is_variable ? b : a;
        if (occurs(variable, other)) {
            why = Mismatch{Mismatch::Kind::Infinite, variable, other};
            return false;
        }
        nodes_[static_cast<std::size_t>(variable)].parent = other;
        return true;
    }

    if (left.name != right.name || left.arrow != right.arrow || left.arguments.size() != right.arguments.size()) {
        why = Mismatch{Mismatch::Kind::Different, a, b};
        return false;
    }
    std::vector<TypeId> left_arguments = left.arguments;
    std::vector<TypeId> right_arguments = right.arguments;
    for (std::size_t i = 0; i < left_arguments.size(); ++i) {
        if (!unify(left_arguments[i], right_arguments[i], why)) return false;
    }
    return true;
}

std::string TypeStore::constructor_name(TypeId t)
{
    const Node& node = nodes_[static_cast<std::size_t>(find(t))];
    return node.is_variable ? std::string() : node.name;
}

std::string TypeStore::to_string(TypeId t, std::map<TypeId, std::string>* names)
{
    t = find(t);
    const Node node = nodes_[static_cast<std::size_t>(t)];  // a copy: the recursion calls find()
    if (node.is_variable) {
        if (!names) return "?" + std::to_string(t);
        auto [it, inserted] = names->try_emplace(t);
        if (inserted) {
            std::size_t n = names->size() - 1;  // ?a .. ?z, then ?a1, ?b1, ...
            it->second = "?" + std::string(1, static_cast<char>('a' + n % 26)) + (n >= 26 ? std::to_string(n / 26) : "");
        }
        return it->second;
    }
    if (node.arguments.empty() && !node.arrow) return node.name;
    std::string out = node.name + "(";
    std::size_t shown = node.arrow ? node.arguments.size() - 1 : node.arguments.size();
    for (std::size_t i = 0; i < shown; ++i) {
        if (i) out += ", ";
        out += to_string(node.arguments[i], names);
    }
    out += ")";
    if (node.arrow) out += " -> " + to_string(node.arguments.back(), names);
    return out;
}

}  // namespace omni
