[sgcl](../../README.md) › [concurrent](../README.md) › [cache](README.md)

# sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>::get

```cpp
optional<T> get(const Key& key) noexcept(std::is_nothrow_copy_constructible_v<T>);    // (1)
template<class K> optional<T> get(const K& key)                                       // (2)
    noexcept(std::is_nothrow_copy_constructible_v<T>);
```

Returns a copy of the value under `key`, or nothing: the key is absent, or its entry is older than the time to
live, in which case the `get` erases it. A hit stores the cache's current tick into the entry, the stamp the
evictions compare, and only when it differs from the one there.

1. Looks up `key`.
2. Looks up a key of another type, with no `Key` built for the search: a `string_view` or a literal for a `string`
   key. Takes part only when `Hash` and `KeyEqual` both have `is_transparent`.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key to look up |

## Return value

A copy of the value, or `nullopt` when the key is absent or stale. `optional` is the alias of `std::optional`
([aliases](../../core/aliases.md)).

## Complexity

Constant on average: the map's search, a load of the entry's box, the tick, the stamp and the thread's stripe.

## Exceptions

What the copy constructor of `T` throws; none when it is noexcept.

When the copy throws, the cache is as the `get` found it, but for the stamp of the entry and the count of the
hit.

## Notes

A `get` that finds the entry fresh, or no entry, is lock-free, not wait-free: the map's search, then the entry's
value by an atomic load, read again while a `put` replaces it between the load's two reads. It writes nothing shared
but the stamp, one relaxed store when the cache's tick has moved since the entry's stamp, and the count of the hit or
the miss on the thread's own stripe, besides what the map's lookup writes ([map::find](../map/find.md)): the dummy of
a bucket without one, and, after the map's buckets in use fell (in a cache with a weight function whose entries
went), the dead dummies passed, taken out lock-free after the answer by a lookup that has passed a small, fixed
number of them. A `get` that finds the entry stale erases it and counts a miss: without a weight function by the
map's lock-free erasure; with one the erasure takes the entry's lock, which a `put` replacing that entry's value
holds for a few stores (a short spin, then a park until the unlock: [Rules](README.md#rules)). The value is copied
out because another thread may evict the entry the moment after: the copy is the caller's, whatever happens to the
entry.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <string_view>

using namespace sgcl;

int main() {
    concurrent::cache<string, int> ages(10);
    ages.put("Ada", 36);

    if (auto age = ages.get("Ada")) {  // a literal: no string made for the search
        println("Ada is {}", *age);
    }
    std::string_view name = "Grace";
    println("{}", ages.get(name).has_value());
    println("{} hit, {} missed", ages.hits(), ages.misses());
}
```

Output:

```text
Ada is 36
false
1 hit, 1 missed
```

## See also

- [get_or_compute](get_or_compute.md): computes and puts the value the `get` did not find
- [put](put.md): inserts or replaces a value
- [hits](hits.md), [misses](misses.md): the counts of the gets
- [sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>](README.md)
