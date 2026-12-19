[sgcl](../../README.md) › [concurrent](../README.md) › [family](README.md)

# sgcl::concurrent::family::lookup\<T\>

```cpp
#include <sgcl/concurrent/family.h>   // or <sgcl/concurrent.h>

namespace sgcl::concurrent::family {
    template<class T = void>
    struct lookup;  // try_emplace(k, x), value_or(k, x) -> mapped_type; implies associative<T>
}
```

The family of the lock-free maps read by their key: whatever is an [associative](associative.md) container of the
module and also adds a value only when its key is absent, gives the value under a key as a copy, and declares the
family in one line. Its members are [map](../map/README.md), the hash map, and [sorted_map](../sorted_map/README.md),
the skip list. The kind `T` is the element `begin()` gives, `lookup<pair<const K, T>>`, as in
[associative](associative.md); `lookup<>` for any map.

It is the concurrent counterpart of core's [lookup](../../core/family/lookup.md), and smaller on purpose: there
`try_get` gives a pointer into the map, which here would keep nothing once another thread erased the element, so the
value comes out as a copy, and there is no `get`, `keys` or `values`. The family is static: a function over it takes
the full class and calls its operations through its own type.

## Contract

What a function over `req::declares<concurrent::family::lookup<>> auto&` may call: every member of
[associative](associative.md)'s contract, and these.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `mapped_type` | member type | the value under a key | required | — |
| `try_emplace(k, x)` | `try_emplace(const key_type&, const mapped_type&)`, exactly `pair<iterator, bool>` | the element made from `k` and `x` only when `k` is absent, with one search, and where it is; lock-free and linearizable | required | as `find`, then a compare-exchange |
| `value_or(k, x)` | `value_or(const key_type&, const mapped_type&) const`, exactly `mapped_type` | a copy of the value under `k`, or of `x` when the key is absent; lock-free as `find` is, writing what `find` writes; an element erased after the search found it is read as it was | required | as `find`, plus the copy |

The contract asks for no `noexcept`; the library's maps make `value_or` as `noexcept` as the value's copy, and
`try_emplace` as the element's construction.

`value_or` by a key of another type, where the map's hash and equality or its order are transparent, and
`lower_bound` and `upper_bound` of the sorted map are each class's own (the first its provider's), not the
family's.

## Implications

`lookup<T>` implies [associative\<T\>](associative.md): a map read by its key is a lock-free map by its one line,
and must meet that contract too. It is implied by nothing, and implies none of core's families ([associative:
Implications](associative.md)).

## Provider

[concurrent::mixin::lookup\<D\>](../mixin/lookup/README.md) gives, over the class's own `find` and `end`,
[value_or](../mixin/lookup/value_or.md) by the key type and, where the map's lookups take one, by a key of another
type, inline: what a call costs is the class's `find` and the copy. Both members of the library derive it;
`try_emplace` is each map's own, its body following the structure. It looks at no family and declares nothing.

## Value

None. Nothing in the library keeps a map whose type it does not know: a key is looked up or added one at a time, and
the maps of the library's own modules ([time](../../time/README.md)'s zones among them) are `concurrent::map`s by
their type.

## The form of a function

- A function over any map takes the full class, `const req::declares<concurrent::family::lookup<>> auto&` where it
  reads by the key, `req::declares<concurrent::family::lookup<>> auto&` where it adds; the class's own member runs,
  or the provider's, a static call, and nothing is made at the call.
- A test checks membership with `static_assert(req::declares<T, concurrent::family::lookup<>>)`, and its negation
  for a type outside the family: a set of the module, a map of core, a class of the program with the members and no
  line.

## A class of the program

A class joins by the line, `using families = sgcl::families<concurrent::family::lookup<T>>;`, and the members of
both contracts. It may derive `concurrent::mixin::lookup<D>` and write `find` and `end` beside its own
`try_emplace`: the provider gives `value_or`. Every function of the form above, and every function over
[associative](associative.md), takes it then. A class derived from a member inherits its line and is a member too.

## Satisfied by

- [map](../map/README.md), [sorted_map](../sorted_map/README.md), and a class derived from either;
- a class with the line and both contracts, with or without the provider.

Not by the sets ([set](../set/README.md), [sorted_set](../sorted_set/README.md)), which have keys and no values,
nor by core's maps, whose [lookup](../../core/family/lookup.md) gives `try_get` into the map, nor by a
[cache](../cache/README.md), nor by a class with the same members and no line.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any lock-free map of int to long: the values of some keys, 0 for the absent
long total(const req::declares<concurrent::family::lookup<pair<const int, long>>> auto& m) {
    long sum = 0;
    for (int k : range(1, 4)) {
        sum += m.value_or(k, 0);
    }
    return sum;
}

// A class derived from a member inherits its line
struct ranks : concurrent::sorted_map<int, long> {};

int main() {
    concurrent::map<int, long> hits;
    hits.try_emplace(1, 10);
    hits.try_emplace(2, 20);
    ranks top;
    top.try_emplace(2, 5);
    println("{} {}", total(hits), total(top));
    println("{} {} {}", req::declares<concurrent::map<int, long>, concurrent::family::associative<>>,
            req::declares<concurrent::set<int>, concurrent::family::lookup<>>,
            req::declares<concurrent::map<int, long>, family::lookup<>>);
}
```

Output:

```text
30 5
true false false
```

## See also

- [The families of concurrent](README.md)
- [concurrent::mixin::lookup](../mixin/lookup/README.md): the provider, `value_or`
- [associative](associative.md): every lock-free map and set, which a map is
- [family::lookup](../../core/family/lookup.md): core's maps read by their key
- [req::declares](../../core/req/declares.md)
