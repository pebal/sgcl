[sgcl](../../README.md) › [hash](../README.md) › [family](README.md)

# sgcl::hash::family::consistent_hash

```cpp
#include <sgcl/hash/family.h>   // or <sgcl/hash.h>

namespace sgcl::hash::family {
    struct consistent_hash;  // add(node), remove(node) -> bool, pick(key) -> optional<string>,
                             // pick(key, count) -> vector<string>, size(), empty(), nodes(), clone()
}
```

The family of the consistent hashes of named nodes: whatever sends a key to one of a set of nodes so that a change
of the set moves as few keys as can be, gives a key's first nodes in order, where its replicas go, and declares the
family in one line. Its members are [rendezvous](../rendezvous/README.md), a walk of every node's score for a few to
some tens of nodes, and [ring](../ring/README.md), a binary search of the points of a ring for many. A weight is of
each one's own kind — a share of the keys, a `double`, in rendezvous; a count of points, a whole number, in a ring —
so the contract asks for `add` of a node alone, the weight's default. [jump](../jump.md), a function over buckets
numbered by the program, has no nodes and is no member. The family is static: a function over it takes the full
class and calls its operations through its own type.

## Contract

What a function over `req::declares<hash::family::consistent_hash> auto&` may call: `add` and `remove` on an object
it may change, the rest on a `const` one.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `add(node)` | `add(const string&)`, a weight of the member's kind as an optional second argument | adds a node, or gives one its new weight | required | the member's: rendezvous constant on average; a ring linear in its points, the node's own k points sorted (k log k) and merged |
| `remove(node)` | `remove(string_view)`, or another form a `const string&` reaches, exactly `bool` | takes a node out; whether it was there | required | the member's: rendezvous linear in the nodes after it; a ring linear in its points, the node's dropped in one pass |
| `pick(key)` | `pick(string_view) const`, or another form a `const string&` reaches, exactly `optional<string>` | the key's node, none when there are no nodes | required | rendezvous linear in the nodes, ring logarithmic in its points |
| `pick(key, count)` | `pick(string_view, size_t) const`, or another form a `const string&` reaches, exactly `vector<string>` | the key's first `count` distinct nodes in order, all of them when there are fewer | required | rendezvous linear in the nodes, ring in the points walked |
| `size()` | `size() const`, exactly `size_t` | the number of nodes | required | constant |
| `empty()` | `empty() const`, exactly `bool` | whether there are no nodes | required | constant |
| `nodes()` | `nodes() const` | the nodes with their weights, in the order they were added | required | linear in the nodes |
| `clone()` | `clone() const`, exactly the class | a copy of the nodes that changes on its own | required | the member's: rendezvous linear in the nodes, a ring in its nodes and its points, which it copies |

The contract asks for no `noexcept`.

## Implications

`consistent_hash` implies nothing and is implied by nothing.

## Provider

None. Each member computes in a way of its own, and they share the shape of a call, not a body.

## Value

None. Nobody keeps "any consistent hash" past a call, and the program names the one it chose.

## The form of a function

- A function over any consistent hash takes the full class,
  `const req::declares<hash::family::consistent_hash> auto& nodes`, and calls `nodes.pick(key)`: the class's own
  member runs, a static call, and nothing is made at the call. One that adds or removes nodes takes
  `req::declares<hash::family::consistent_hash> auto&`; a task takes it by value, a copy of the handle, which shares
  the nodes.
- A test checks membership with `static_assert(req::declares<T, hash::family::consistent_hash>)`, and its negation
  for a type outside the family: a hasher ([crc32](../crc32/README.md)), a class of the program with the eight
  members and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<hash::family::consistent_hash>;`, and the eight members
of the contract's shape; every function of the form above takes it then.

## Satisfied by

- [rendezvous](../rendezvous/README.md), [ring](../ring/README.md);
- a class with the line and the eight members.

Not by [jump](../jump.md), a function; nor by a hasher; nor by a class with `add`, `remove` and `pick` and no line.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

// Where each key's two copies go, by any consistent hash
void place(const string& name, const req::declares<hash::family::consistent_hash> auto& nodes) {
    for (auto key : {"user:1", "user:2"}) {
        vector<string> two = nodes.pick(key, 2);
        println("{} {}: {} copies, {}", name, key, two.size(), two[0] != two[1]);
    }
}

int main() {
    hash::rendezvous r;
    hash::ring g;
    for (auto n : {"a", "b", "c"}) {
        r.add(n);
        g.add(n);
    }
    place("rendezvous", r);
    place("ring", g);
    println("{} {}", req::declares<hash::ring, hash::family::consistent_hash>,
            req::declares<hash::crc32, hash::family::consistent_hash>);
}
```

Output:

```text
rendezvous user:1: 2 copies, true
rendezvous user:2: 2 copies, true
ring user:1: 2 copies, true
ring user:2: 2 copies, true
true false
```

## See also

- [The families of hash](README.md)
- [rendezvous](../rendezvous/README.md), [ring](../ring/README.md): the members
- [jump](../jump.md): buckets numbered by the program, no nodes
- [hasher](hasher.md): the other family of hash
- [req::declares](../../core/req/declares.md)
