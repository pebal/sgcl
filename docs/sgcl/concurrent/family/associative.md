[sgcl](../../README.md) › [concurrent](../README.md) › [family](README.md)

# sgcl::concurrent::family::associative\<T\>

```cpp
#include <sgcl/concurrent/family.h>   // or <sgcl/concurrent.h>

namespace sgcl::concurrent::family {
    template<class T = void>
    struct associative;  // begin(), end(), find(k), contains(k), count(k), insert(v), emplace(v),
                         // erase(k), erase(it), clear(), size(), empty()
}
```

The family of the lock-free maps and sets shared by any number of threads: whatever finds, inserts and erases by a
key with no lock, is walked weakly consistently, destroys an element with its node once no thread reads it, and
declares the family in one line. Its members are the four of the module: [map](../map/README.md) and
[set](../set/README.md), the split-ordered list of Shalev and Shavit, and [sorted_map](../sorted_map/README.md) and
[sorted_set](../sorted_set/README.md), the skip list of Herlihy and Shavit. The kind `T` is the element `begin()`
gives: `associative<pair<const K, T>>` for a map, `associative<K>` for a set, `associative<>` for any. The family is
static: a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `req::declares<concurrent::family::associative<>> auto&` may call; the lookups and the walk on
a `const` object.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `key_type`, `value_type`, `size_type`, `iterator`, `const_iterator` | member types | the key; the element; the type of `size()`; the iterators | required | — |
| `begin()`, `end()` | `begin() const`, a forward iterator; `end() const`, its sentinel | a weakly consistent walk: the iterator holds its node, valid whatever the other threads do, skips the elements erased since it passed them, may or may not see the ones inserted meanwhile | required | `end`: constant; `begin`: in `map` and `set` the dummies between the start of the walks and the first element, the dead ones taken out once ([map: How it works](../map/README.md#how-it-works)), in the sorted ones constant plus the erased nodes not unlinked yet |
| `find(k)` | `find(const key_type&) const`, exactly `const_iterator` | the element under `k`, or `end()`; lock-free, not wait-free (a word the search follows is read again while another thread changes that very word); writing nothing of the sorted ones; in the hash ones nothing but the dummy of a bucket without one, which the first lookup of such a bucket makes, and a lookup that has passed a small, fixed number of dead dummies of buckets no longer in use takes them out after its answer ([map: find](../map/find.md#notes)) | required | constant on average in the hash ones, logarithmic, expected, in the sorted ones |
| `contains(k)`, `count(k)` | `contains(const key_type&) const`, exactly `bool`; `count(…) const`, exactly `size_type` | whether `k` is there; 1 or 0 | required | as `find` |
| `insert(v)`, `emplace(v)` | `insert(const value_type&)`, `emplace(const value_type&)`, exactly `pair<iterator, bool>` | the element added when its key is absent, and where it is; lock-free and linearizable | required | as `find`, then a compare-exchange |
| `erase(k)` | `erase(const key_type&)`, exactly `size_type` | the element under `k` taken out, 1 or 0; lock-free and linearizable; the element destroyed by the collector with its node | required | as `find`, then a compare-exchange to mark and one to unlink; in `map` and `set` plus the dead dummies the search passes, which it takes out, each once; the erasure that lowers the buckets in use writes one word |
| `erase(it)` | `erase(const_iterator)`, exactly `iterator` | the element at `it` taken out, and the iterator after it | required | as `erase(k)` |
| `clear()` | `clear()` | every element taken out | required | linear in the elements, in `map` and `set` plus the dummies, those of the peak not yet taken out included, in one walk after the buckets in use are lowered to the floor |
| `size()` | `size() const`, exactly `size_type` | the number of elements, a snapshot under concurrent modification | required | constant in the hash ones, linear in the sorted ones |
| `empty()` | `empty() const`, exactly `bool` | whether there was no element at the moment of the look | required | as `begin` |

The contract asks for no `noexcept`; the library's members make the lookups, the walk and `clear`, `size` and
`empty` `noexcept`, and the insertions as `noexcept` as the element's construction.

`try_emplace` and `value_or` of the maps ([lookup](lookup.md)), `lower_bound` and `upper_bound` of the sorted ones,
the bucket interface and `reserve` of the hash ones, and the lookups by a key of another type are each class's own,
not the family's.

## Implications

`associative<T>` implies nothing; it is implied by [lookup\<T\>](lookup.md), so a map read by its key is associative
by its line. It implies none of core's families on purpose: the maps and sets here are not
[enumerable](../../core/family/enumerable.md) nor core's [lookup](../../core/family/lookup.md). Core's functions
over a range call `begin()` per step and assume it constant, which `begin()` of the hash ones is not after erasures;
they answer about the elements of one moment, which a weakly consistent walk never shows; and core's provider of the
maps gives a pointer into the map, which here would keep nothing once another thread erased the element. They remain
ranges of `std`, `std::ranges::forward_range`, so a range-for and the algorithms of `std::ranges` walk them.

## Provider

None. The split-ordered list and the skip list share no body, and every member gives the operations itself.

## Value

None. Nothing in the library keeps a map or set whose type it does not know: a key is looked up or added one at a
time, and a structure shared by threads has one place, reached by reference.

## The form of a function

- A function over any map or set takes the full class,
  `const req::declares<concurrent::family::associative<>> auto&` where it looks up or walks, and
  `req::declares<concurrent::family::associative<>> auto&` where it inserts or erases; the class's own member runs,
  a static call, and nothing is made at the call.
- A function over the sets of one key asks for the kind, `concurrent::family::associative<int>`, and over the maps
  of one key and value `associative<pair<const string, int>>`.
- A test checks membership with `static_assert(req::declares<T, concurrent::family::associative<>>)`, and its
  negation for a type outside the family: core's maps and sets, a class of the program with the members and no
  line.

## A class of the program

A class joins by the line, `using families = sgcl::families<concurrent::family::associative<T>>;`, the member types
and the members of the contract's shape; no provider is needed. Every function of the form above takes it then. A
class derived from a member inherits its line and is a member too.

## Satisfied by

- [set](../set/README.md), [sorted_set](../sorted_set/README.md), and, by their line of [lookup](lookup.md),
  [map](../map/README.md) and [sorted_map](../sorted_map/README.md);
- a class with the line and the contract;
- a class derived from one of them.

Not by core's maps and sets ([map](../../core/map/README.md), [sorted_set](../../core/sorted_set/README.md), …),
ranges of the library that are not shared by threads, nor by [weak_map](../weak_map/README.md) and
[weak_set](../weak_set/README.md), whose entries die with their objects
([family::weak_container](../../core/family/weak_container.md)), nor by a [cache](../cache/README.md), whose `get` and
`put` keep a time to live and a weight, nor by an [intern](../intern/README.md) pool, nor by a class with the same
members and no line.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <ranges>

using namespace sgcl;

// Any lock-free map or set: the elements, counted by a walk
size_t walk(const req::declares<concurrent::family::associative<>> auto& table) {
    size_t n = 0;
    for (auto it = table.begin(); it != table.end(); ++it) {
        ++n;
    }
    return n;
}

// Any lock-free set of int: ten keys in, the even ones out again
void keep_odd(req::declares<concurrent::family::associative<int>> auto& ids) {
    for (int i : range(10)) {
        ids.insert(i);
    }
    for (int i = 0; i < 10; i += 2) {
        ids.erase(i);
    }
}

int main() {
    concurrent::set<int> hashed;
    concurrent::sorted_set<int> sorted;
    keep_odd(hashed);
    keep_odd(sorted);
    concurrent::sorted_map<string, int> scores = {{"ada", 3}, {"alan", 5}};
    println("{} {} {}", walk(hashed), walk(sorted), walk(scores));

    using scores_type = concurrent::sorted_map<string, int>;
    println("{} {}", req::declares<scores_type, concurrent::family::associative<pair<const string, int>>>,
            req::declares<concurrent::cache<int, int>, concurrent::family::associative<>>);
    println("{} {}", req::declares<concurrent::set<int>, family::enumerable<>>,
            std::ranges::forward_range<concurrent::set<int>>);
}
```

Output:

```text
5 5 2
true false
false true
```

## See also

- [The families of concurrent](README.md)
- [lookup](lookup.md): the maps among them, read by their key
- [map: How it works](../map/README.md#how-it-works): what `begin()` and `empty()` of the hash ones cost after
  erasures
- [family::enumerable](../../core/family/enumerable.md), [family::lookup](../../core/family/lookup.md): core's ranges and
  maps, which these are not
- [req::declares](../../core/req/declares.md)
