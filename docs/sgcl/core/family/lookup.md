[sgcl](../../README.md) › [core](../README.md) › [family](README.md)

# sgcl::family::lookup\<T\>

```cpp
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::family {
    template<class T = void>
    struct lookup;  // a map read by its key: mapped_type, find(key); implies enumerable<T>
}
```

A map read by its key: `find(key)` gives an iterator to the entry, `end()` when the key is absent, and
`mapped_type` names the value under a key. A map is walked as a range of its pairs, and the kind `T` is that
pair, the map's `value_type`: `family::lookup<pair<const string, int>>` for a `sorted_map<string, int>`. The
family is static: its operations are called per key, on the library's classes and the program's, each through
its own type ([the families](README.md)).

## Contract

What a function over `const req::declares<family::lookup<>> auto&` may call:

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `key_type` | `using key_type` | The type of a key | Always | None |
| `mapped_type` | `using mapped_type` | The type of the value under a key | Always | None |
| `begin()` | `It begin() const` | A forward iterator to the first entry, of the type `T` when the kind is given | Always | Constant |
| `end()` | `S end() const` | The sentinel of `begin()`'s iterator | Always | Constant |
| `find(key)` | `It find(const key_type&) const` | The entry under a key, `end()` when absent | Always | The map's own: constant on average in a hash map, logarithmic in a sorted or flat one |

The contract asks for no `noexcept`.

## Implications

It implies [enumerable](enumerable.md): a map is a range of its pairs. Nothing implies it.

## Provider

[mixin::lookup](../mixin/lookup/README.md) gives a member the reads `std::map` makes a program write by hand —
`get`, `try_get`, `value_or`, `contains_key`, `values_of`, and the views `keys` and `values` — each one `find`
(`values_of` one `equal_range`, where the map has it) and no exception, none allocating; it looks at no other
family. A member derives it for the shared code and keeps the line that declares the family.

## Value

None. The family is static: its operations are called per key, and nothing keeps a map of an erased type past
the call (DESIGN 786).

## The form of a function

A function takes the full class, `const req::declares<family::lookup<>> auto&`, or with its kind,
`family::lookup<pair<const string, int>>`, and calls the contract's and the provider's methods by name; one that
writes takes `req::declares<family::lookup<>> auto&`, a sink or a coroutine takes it by value. A test checks
membership with `static_assert(req::declares<map<string, int>, family::lookup<>>)` and its negation for a type
outside, `static_assert(!req::declares<set<string>, family::lookup<>>)`.

## A class of the program

A class joins with the line `using families = sgcl::families<family::lookup<pair<const K, V>>>;` after its first
`public:`, the member types `key_type` and `mapped_type`, `begin()`, `end()` and `find`; deriving
`mixin::lookup<C>` gives it the provider's reads. A type the program cannot change joins through one
specialization of `family_traits`, the one place that knows its spelling.

## Satisfied by

- `map`, `multimap`, `ordered_map`, `sorted_map`, `sorted_multimap`, `flat_map`, `flat_multimap`,
  `immutable::map`.

Not by the sets, which have keys and no values, nor by the weak containers, which are keyed by an object and
not read as a range of pairs, nor by the maps of [concurrent](../../concurrent/README.md), which declare a
family of their own.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any map of the library: the provider's value_or, one find and no exception
int price(const req::declares<family::lookup<>> auto& prices, const string& item) {
    return prices.value_or(item, 0);
}

int main() {
    map<string, int> shop = {{"apple", 3}, {"pear", 4}};
    sorted_map<string, int> market = {{"apple", 2}};
    println("{} {} {}", price(shop, "pear"), price(market, "apple"), price(market, "plum"));
    println("{} {}", req::declares<set<string>, family::lookup<>>,
            req::declares<sorted_map<int, int>, family::lookup<pair<const int, int>>>);
}
```

Output:

```text
4 2 0
false true
```

## See also

- [The families](README.md)
- [mixin::lookup](../mixin/lookup/README.md): the provider, the members it gives
- [enumerable](enumerable.md): what it implies
- [req::declares](../req/declares.md)
