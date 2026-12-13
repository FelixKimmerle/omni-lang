// =============================================================================
// typing/types.hpp — types, type variables and unification
// =============================================================================
//
// A static type system answers "what kind of value can this expression
// produce?" before the program runs. omni's types are TERMS built from
//
//     constructors   int, bool, void, array(int), fn(int, bool) -> int, ...
//     variables      ?1, ?2, ...  "some type, not known yet"
//
// A constructor has a name and argument types; `fn(a, b) -> r` is the
// constructor `fn` with the arguments a, b, r and the ARROW flag set, which
// only changes how it is printed. The names mean nothing to the store: a
// .lang file can invent any constructor it likes (`int`, `array`, `ptr`,
// `struct_Point`, ...).
//
// UNIFICATION. The checker (typing/checker.hpp) does not compute types
// directly. It collects EQUATIONS between types ("the condition of an `if`
// has the type bool", "the argument has the parameter's type") and solves
// each one immediately with unification (Robinson, 1965):
//
//     unify(a, b):
//         find the current representative of a and of b
//         if they are the same:                  done
//         if one is a variable ?x:                bind ?x to the other
//                                                 (unless ?x occurs inside it)
//         if both are constructors with the same name, arrow flag and
//         number of arguments:                    unify the arguments pairwise
//         otherwise:                              a type error
//
// Binding a variable is permanent: from then on ?x *is* that type. This is
// how information flows in both directions: in `auto x = 5;` the variable
// for x's type gets bound to int by the initialiser, and every later use of
// x sees int.
//
// UNION-FIND. Bindings are stored as a forest: every variable points to the
// type it was bound to (or to nothing). `find` follows the pointers to the
// end of the chain, the REPRESENTATIVE, and shortens the chain on the way
// back (path compression), so chains stay short.
//
// OCCURS CHECK. Unifying ?x with array(?x) would need an infinite type
// array(array(array(...))). Before binding ?x to t we check that ?x does not
// occur in t, and report an error otherwise.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace omni {

/// A type is an index into the TypeStore.
using TypeId = std::int32_t;

class TypeStore {
public:
    /// A new, unbound type variable.
    TypeId fresh();
    /// A constructor type such as int (no arguments) or array(int).
    /// With `arrow`, the last argument is the result: fn(a, b) -> r.
    TypeId constructor(std::string name, std::vector<TypeId> arguments = {}, bool arrow = false);

    /// The representative of t: t itself, or what its variable is bound to.
    TypeId find(TypeId t);

    /// Why two types could not be unified.
    struct Mismatch {
        enum class Kind { Different, Infinite } kind;
        TypeId found;     // the representatives that clashed (for Infinite:
        TypeId expected;  // `found` is the variable, `expected` the type it occurs in)
    };
    /// Makes a and b equal. Returns false and fills `why` if that is
    /// impossible. On failure, bindings made before the clash stay; the
    /// checker stops at the first error anyway.
    bool unify(TypeId a, TypeId b, Mismatch& why);

    /// A readable form: int, array(?3), fn(int, int) -> bool. Variables are
    /// shown by number, unless `names` is given: then they are called ?a,
    /// ?b, ... in order of appearance, and the map remembers the names, so
    /// that several types in one error message agree on them.
    std::string to_string(TypeId t, std::map<TypeId, std::string>* names = nullptr);

    /// The constructor name of t's representative, or "" if it is an unbound variable.
    std::string constructor_name(TypeId t);

    std::size_t size() const { return nodes_.size(); }

private:
    struct Node {
        bool is_variable = true;
        TypeId parent = -1;            // variables: what it is bound to (-1: unbound)
        std::string name;              // constructors
        std::vector<TypeId> arguments;
        bool arrow = false;
    };

    bool occurs(TypeId variable, TypeId t);

    std::vector<Node> nodes_;
};

}  // namespace omni
