[sgcl](../../README.md) › [encoding](../README.md) › [family](README.md)

# sgcl::encoding::family::builder

```cpp
#include <sgcl/encoding/family.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding::family {
    struct builder;  // push_back(element) -> T&, set(name, value) -> T&, build()
}
```

The family of the builders of a node a part at a time, without the copy of the whole node each step of a value
makes: whatever adds an element, `push_back`, a named part, `set(name, value)`, each returning the builder for the
next, hands the node out and is left empty, `build()`, and declares the family in one line. Its members are
[json::builder](../json-builder/README.md) and [xml::builder](../xml-builder/README.md). The node and its parts are
each format's own: an element of an array or a child of an element, a member of an object or an attribute. The
family is static: a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `req::declares<encoding::family::builder> auto&` may call, on an object it may change.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `build()` | `build()`, giving the format's node | the node built, the builder left empty | required | the format's: linear in the parts gathered (json, xml) |
| `push_back(element)` | `push_back(e)`, exactly `T&`, for `e` of the type `build()` gives | an element added at the end | required | the format's: amortized constant (json, xml) |
| `set(name, value)` | `set(const string&, const string&)`, exactly `T&` (a format may take more than a string as the value) | a named part: a member of an object, an attribute | required | the format's: amortized constant (json, a key set twice keeping its last value), linear in the attributes set (xml) |

The contract asks for no `noexcept`.

## Implications

`builder` implies nothing and is implied by nothing.

## Provider

None. What a node is made of is its format's, and the members share the shape of a call and not a body.

## Value

None. A builder is used where it was made and hands its node out.

## The form of a function

- A function over any builder takes the full class, `req::declares<encoding::family::builder> auto& b`, a reference
  it may add to, and calls `b.push_back(e)`, `b.set(name, value)`, `b.build()`: the class's own members run, a
  static call, and nothing is made at the call; a function that keeps the builder or hands it on takes it by value.
- A test checks membership with `static_assert(req::declares<T, encoding::family::builder>)`, and its negation for a
  type outside the family: the values of a format, whose `set` and `push_back` give a new value, the
  [token writers](token_writer.md), the builders of the containers.

## A class of the program

A class joins by the line, `using families = sgcl::families<encoding::family::builder>;`, and the three members of
the contract's shape; every function of the form above takes it then.

## Satisfied by

- [json::builder](../json-builder/README.md), [xml::builder](../xml-builder/README.md);
- a class with the line and the three members.

Not by the values of a format, whose `set` and `push_back` give a new value, nor by the
[token writers](token_writer.md) or the builders of the containers
([immutable::map::builder](../../immutable/map-builder/README.md) and the others), nor by a class with the same
members and no line.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any builder, handed over: the same two named parts, set
auto tagged(req::declares<encoding::family::builder> auto b) {
    return b.set("id", "42").set("lang", "pl").build();
}

int main() {
    println(tagged(encoding::json::builder()).to_string());
    println(tagged(encoding::xml::builder("user")).to_string());
    println("{} {}", req::declares<encoding::xml::builder, encoding::family::builder>,
            req::declares<encoding::json::writer, encoding::family::builder>);
}
```

Output:

```text
{"id":"42","lang":"pl"}
<user id="42" lang="pl"/>
true false
```

## See also

- [The families of encoding](README.md)
- [json::builder](../json-builder/README.md), [xml::builder](../xml-builder/README.md): the members
- [token_writer](token_writer.md): a text written a piece at a time instead of a node
- [req::declares](../../core/req/declares.md)
