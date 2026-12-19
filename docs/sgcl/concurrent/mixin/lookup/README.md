[sgcl](../../../README.md) › [concurrent](../../README.md) › [mixin](../README.md)

# sgcl::concurrent::mixin::lookup\<D\>

```cpp
#include <sgcl/concurrent/mixin/lookup.h>   // or <sgcl/concurrent.h>

namespace sgcl::concurrent::mixin {
    template<class D>
    class lookup;
}
```

`sgcl::concurrent::mixin::lookup<D>` is the provider of [family::lookup](../../family/lookup.md), the lock-free maps
read by their key: [map](../../map/README.md), the hash map, and [sorted_map](../../sorted_map/README.md), the skip
list. What it gives is the read the two write the same over their `find`: [value_or](value_or.md), the value under a
key as a copy, or a fallback, by the key type and by a key of another type where the map's lookups take one.

It is the concurrent counterpart of core's [mixin::lookup](../../../core/mixin/lookup/README.md), and smaller on
purpose: there `try_get` gives a pointer into the map, which here would keep nothing once another thread erases the
element, so the value comes out as a copy, and there is no `get`, `keys` or `values`. `try_emplace`, which builds
the element only when the key is absent, with one search, stays with each map: its body follows the structure. Both
maps of the module derive it; a map of the program may too. The class declares the family in its own `families`
line; the provider declares nothing and looks at no family.

## Rules

- **What the class gives.** `D` names itself as the argument
  (`class sorted_map : public mixin::lookup<sorted_map<Key, T, Compare>>`), declares
  [family::lookup](../../family/lookup.md) in its own line, and gives `key_type`, `mapped_type`, `find(key)` and
  `end()`, and for the second form `hasher` and `key_equal`, or `key_compare`. The provider reaches the class through
  `self()`, a cast of itself to `D`. The provider's default constructor, which every
  constructor of the class runs but a defaulted copy or move (the first object is never one), checks `find` by the key
  type and `end` where the class is complete: a class that lacks them is refused at its first object, by the message
  "sgcl::concurrent::mixin::lookup: the class gives no find(key) and end() (the contract of family::associative)";
  `find` by a key of another type is checked, by the same message, at the call of `value_or` that passes one.
- **The class's own method wins.** A map with its own `value_or` hides the provider's, as C++ hides a base's name.
- **A copy, read lock-free.** `value_or` is the map's `find` and a copy of what it found: lock-free, not wait-free,
  in both maps (a word the search follows is read again while another thread changes that very word); writing
  nothing of a `sorted_map`, and in a `map` what `find` writes, the dummy of a bucket without one, which the first
  lookup of such a bucket makes, the dead dummies of the buckets no
  longer in use taken out once it has passed a small, fixed number of them ([map: find](../../map/find.md#notes)); an
  element another thread erases after the search found it is read as it was. A `tracked_ptr` value is one word to
  copy, and keeps its object alive as long as the copy does.
- **A key of another type** is taken where the map's hash and equality both declare `is_transparent` (`map`), or
  its order does (`sorted_map`); a key of the key type takes the first form, so a literal for a `string` key is
  searched without a `string` made where the map is transparent, and converted to one where it is not.
- **An empty base.** The provider's default constructor is public, `constexpr` and `noexcept`, its copy constructor
  and assignment protected: it is copied only with its class, never taken by value apart from it.
- **A derived class**, `struct mine : concurrent::map<int, int> {}`, derives the provider through its base and
  inherits the base's line: it is a map read by its key, and `value_or` answers for it.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

An empty base: a map keeps its size and layout and its manners, non-copyable and non-movable. Both forms of
`value_or` are inline in the header and call the map's own `find` and `end`, with no virtual call. The iterator
`find` returns holds the element's node until the copy is made, so the collector cannot take the node in between,
and the copy is the value's own copy constructor. The forms name `D`'s `key_type` and `mapped_type` through a
template parameter that is `D` itself, so that they are formed at a call, where the class is complete; they are
called as plain functions, `m.value_or(k, x)`.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The map that derives the provider and names itself as the argument (`class sorted_map : public mixin::lookup<sorted_map<Key, T, Compare>>`). It declares [family::lookup](../../family/lookup.md) in its own line, and gives `key_type`, `mapped_type`, `find` and `end`, and `hasher` and `key_equal` or `key_compare`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | the default constructor, public, `constexpr` and `noexcept`: checks what the class gives |
| `(copy constructor)`, `operator=` | protected: the provider is never taken by value |

#### Lookup

| Function | Description |
|---|---|
| [value_or](value_or.md) | a copy of the value under a key, or a fallback |

## Example

A class of the program over the module's hash map: it derives the provider through its base and inherits the
base's line, so `value_or` answers through the base's `find`.

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct port_table : concurrent::map<string, int> {
    using concurrent::map<string, int>::map;
};

int main() {
    port_table ports = {{"http", 80}, {"ssh", 22}};
    for (const char* service : {"http", "ssh", "gopher"}) {
        print("{} ", ports.value_or(service, 0));
    }
    println();
}
```

Output:

```text
80 22 0 
```

## See also

- [family::lookup](../../family/lookup.md): the contract, and the form a function takes
- [map](../../map/README.md), [sorted_map](../../sorted_map/README.md): the maps that derive it
- [mixin::lookup](../../../core/mixin/lookup/README.md): core's maps read by their key
- [the mixins of concurrent](../README.md)
