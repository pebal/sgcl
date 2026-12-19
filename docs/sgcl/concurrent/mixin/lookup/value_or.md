[sgcl](../../../README.md) › [concurrent](../../README.md) › [mixin](../README.md) › [lookup](README.md)

# sgcl::concurrent::mixin::lookup\<D\>::value_or

```cpp
template<class E = D>
    requires std::same_as<E, D>
E::mapped_type value_or(const E::key_type& key,                                 // (1)
                        const E::mapped_type& fallback) const
    noexcept(std::is_nothrow_copy_constructible_v<typename E::mapped_type>);
template<class K, class E = D>
    requires std::same_as<E, D> && (!std::same_as<K, typename E::key_type>)
E::mapped_type value_or(const K& key,                                           // (2)
                        const E::mapped_type& fallback) const
    noexcept(std::is_nothrow_copy_constructible_v<typename E::mapped_type>);
```

Returns a copy of the value under `key`, or a copy of `fallback` when the map holds no element under it: the map's
`find` — [map::find](../../map/find.md), [sorted_map::find](../../sorted_map/find.md) — and a copy of what it found,
in one call.

1. The key is of the key type.
2. The key is of any type the map's lookups take. Takes part only when the key is not of the key type and the map's
   `Hash` and `KeyEqual` both declare `is_transparent` (`map`), or its `Compare` does (`sorted_map`): no key of the
   key type is built for the search.

- (1–2) A template over the class alone, `E` being `D`, so that the parameters name `D`'s `key_type` and
  `mapped_type` only at a call, where `D` is complete: it is called as a plain function, `m.value_or(k, x)`. A class
  without `find(key)` and `end()` is refused at its first object, by a message that names them
  ([the provider's rules](README.md#rules)); (2) checks `find` with a key of its type at the call.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key of the value |
| `fallback` | the value returned when the key is not there |

## Return value

A copy of the value under `key`, or a copy of `fallback`.

## Complexity

The search of `find`, plus the copy of the value: constant on average in a `map`, logarithmic in the size of the map,
expected, in a `sorted_map`.

## Exceptions

What the copy of the value throws; none when it is noexcept.

## Notes

The search is that of `find`: lock-free, not wait-free, in both maps (a word it follows is read again while another
thread changes that very word), writing nothing of a `sorted_map` and in a `map` what `find` writes
([sorted_map: find](../../sorted_map/find.md#notes), [map: find](../../map/find.md#notes)). An
element another thread erases after the search found it is read as it was: the search's iterator holds its node
until the copy is made. A `tracked_ptr` value is one word to copy, and the object it holds stays alive as long as
the copy, whatever the map does with its element. A value that another thread writes through an iterator at the
same time is a race the program synchronizes.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Session {
    string user;
};

int main() {
    concurrent::map<string, int> ports = {{"http", 80}, {"https", 443}};
    println("{} {}", ports.value_or("https", 0), ports.value_or("gopher", 70));

    concurrent::map<int, tracked_ptr<Session>> sessions;
    sessions.try_emplace(7, make_tracked<Session>("ada"));

    tracked_ptr session = sessions.value_or(7, nullptr);
    sessions.erase(7);
    println("{} {}", session->user, sessions.value_or(7, nullptr) == nullptr);
}
```

Output:

```text
443 70
ada true
```

In key order:

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::sorted_map<string, int> ports = {{"http", 80}, {"https", 443}};
    println("{} {}", ports.value_or("https", 0), ports.value_or("ftp", 21));
}
```

Output:

```text
443 21
```

## See also

- [map::find](../../map/find.md), [sorted_map::find](../../sorted_map/find.md): an iterator to the element, which
  holds it
- [map::contains](../../map/contains.md), [sorted_map::contains](../../sorted_map/contains.md): checks whether the map
  holds a key
- [map::try_emplace](../../map/try_emplace.md): inserts only when the key is absent
- [sgcl::concurrent::mixin::lookup\<D\>](README.md)
