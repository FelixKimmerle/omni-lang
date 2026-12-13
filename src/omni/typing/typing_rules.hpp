// =============================================================================
// typing/typing_rules.hpp — the `typing` section of a .lang file
// =============================================================================
//
// The typing section turns the grammar into an ATTRIBUTE GRAMMAR (Knuth,
// 1968): every node of the parse tree carries attributes, and every labelled
// alternative says how they relate. omni has two kinds:
//
//   SYNTHESIZED  flows up the tree. Each node has one: its type, written
//                `$$` for the node itself and `$child` for a named child.
//   INHERITED    flows down the tree. A node sets `^name := type` and every
//                node below it can read `^name` (the nearest setting wins).
//                The classic example is the return type of the function a
//                `return` statement is in: the function sets it, the
//                return statement, arbitrarily deep inside, reads it.
//
// The ENVIRONMENT (which names are declared, with which type) is a third,
// built-in inherited attribute with its own clauses: `scope`, `declare` and
// `lookup`.
//
// A typing section lists clauses per label:
//
//     typing {
//         add      : $left = int, $right = int, $$ = int;
//         if       : $cond = bool;
//         block    : scope;
//         var_init : $init = $t, declare(name, $t);
//         use      : $$ = lookup(name);
//         function : before declare(name, fn($params) -> $ret), scope, ^ret := $ret;
//         return   : $value = ^ret;
//     }
//
//   clause := 'scope'                       the children get a new scope
//           | 'before' clause               run it before the children
//           | 'declare' '(' name ',' term ')'  declare a name in the current scope
//           | 'declare' '(' term '.' field ',' term ')'
//                                           declare a field of a struct type
//           | '^' NAME ':=' term            set an inherited attribute
//           | term '=' term                 unify two types ("found = expected")
//   term   := '$$' | '$' child              the type of this node / a child
//           | '?' NAME                      a fresh type variable (one per node)
//           | '^' NAME                      an inherited attribute
//           | 'lookup' '(' name ')'         the declared type of a name
//           | 'type' '(' field ')'          the constructor named by a token: in
//                                           `struct Point`, type(name) is Point
//           | NAME ['(' terms ')'] ['->' term]   a constructor: int, array(?e),
//                                                fn($params) -> $ret
//           | term '.' field                the type of a field of a struct type
//   name   := field ['in' NAME]             names in different namespaces (`in type`)
//                                           do not clash: C keeps struct names
//                                           apart from variable names
//   field  := a token child (its text is the name) or a "literal"
//
// STRUCTS. A field table maps (constructor name, field name) to the field's
// type. `declare(^owner.name, $t)` fills it, `$object.field` reads it. To
// read it, the checker must already know which constructor $object is: the
// type may not be an unsolved variable at that point.
//
// A list child inside constructor arguments stands for the types of all
// its elements: fn($params) -> $ret with three parameters is
// fn(t1, t2, t3) -> r.
//
// The checker (typing/checker.hpp) explains the order in which the clauses
// of a node run.
#pragma once

#include "support/source.hpp"

#include <string>
#include <vector>

namespace omni {

struct TypeTerm {
    enum class Kind {
        Self,         // $$
        Child,        // $name
        Fresh,        // ?name
        Inherited,    // ^name
        Lookup,       // lookup(name) / lookup("name"), in namespace `space`
        Named,        // type(name): a constructor without arguments named by a token
        Constructor,  // name(arguments), with `arrow`: the last argument is the result
        Field,        // arguments[0] . name: the type of a field
    };
    Kind kind = Kind::Self;
    std::string name;
    bool literal = false;  // Lookup, Named, Field: `name` is a literal, not a token child
    std::string space;     // Lookup: the namespace ("" for ordinary names)
    bool arrow = false;
    std::vector<TypeTerm> arguments;
    SourceLoc loc;
};

struct TypeClause {
    enum class Kind {
        Scope,    // scope
        Declare,  // declare(name, right), or with `field`: declare(left.name, right)
        Set,      // ^name := right
        Unify,    // left = right
    };
    Kind kind = Kind::Unify;
    bool before = false;   // `before`: runs before the children are visited
    std::string name;      // Declare: the token child (or literal); Set: the attribute
    bool literal = false;  // Declare: `name` is a literal
    std::string space;     // Declare: the namespace
    bool field = false;    // Declare: a field of the struct type `left`
    TypeTerm left;         // Unify; Declare with `field`: the struct type
    TypeTerm right;        // Declare, Set, Unify
    SourceLoc loc;
};

struct TypingAction {
    std::vector<TypeClause> clauses;
    SourceLoc loc;
};

}  // namespace omni
