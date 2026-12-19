[sgcl](../../README.md) › [concurrent](../README.md) › [cache](README.md)

# sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>::cache

```cpp
explicit cache(size_type capacity, duration ttl = duration::zero(),           // (1)
               unsigned sample = DefaultSample, const Hash& hash = Hash(),
               const KeyEqual& equal = KeyEqual())
    noexcept(std::is_nothrow_copy_constructible_v<Hash> &&
             std::is_nothrow_copy_constructible_v<KeyEqual>);
cache(size_type capacity, options o, const Hash& hash = Hash(),               // (2)
      const KeyEqual& equal = KeyEqual());
cache(const cache&) = delete;                                                 // (3)
```

1. An empty cache that keeps `capacity` entries, none older than `ttl` (no time to live when `ttl` is zero), looking
   at `sample` entries per eviction; `hash` and `equal` go to the map underneath, which gets its buckets for the
   capacity up front (16 at least) and keeps them in use, the floor its buckets in use never fall below.
2. An empty cache of `capacity` with the [options](../cache-options.md): a time to live, a refresh of
   [get_or_load](get_or_load.md), a sample, and a weight function, with which `capacity` is the most the entries
   weigh together (the map then gets its buckets for 16 entries, doubles them with the entries and lowers them as
   the entries go, its array keeping the slots of its peak).
3. The cache is not copyable, and not movable: a structure shared by threads has one place.

## Parameters

| Parameter | Description |
|---|---|
| `capacity` | the number of entries the cache keeps, or with a weight function the most they weigh; 0 keeps nothing, every `put` inserts and evicts; one above `INT64_MAX`, `SIZE_MAX` among them, is taken as `INT64_MAX`, never refused |
| `ttl` | the time to live of an entry, from its last `put`; zero for none, and a negative one makes every entry stale from its `put`. Any `std::chrono::duration` of whole units converts to `duration` |
| `sample` | the number of entries an eviction looks at, `DefaultSample` (8) by default; 0 is taken as 1 |
| `hash` | the hash of the keys |
| `equal` | the equality of the keys |
| `o` | the time to live, the refresh, the sample and the weight function |

## Complexity

Linear in the number of buckets made for the capacity.

## Exceptions

What the copy of `Hash` or `KeyEqual` throws; none when it is noexcept. (2): what the move of the weight function
throws.

## Notes

The capacity, the time to live and the sample are fixed for the life of the cache, and read by
[capacity](capacity.md), [ttl](ttl.md) and [sample_size](sample_size.md); the capacity in effect is at most
`INT64_MAX`. A sample of 16 approximates the order of an exact LRU closer than the default 8, at a longer eviction:
a `put` at capacity measured 1000 ns against 740
([Benchmarks: The cost of a cache operation](../benchmarks.md#the-cost-of-a-cache-operation)). Without a weight
function the map gets its buckets for the capacity up front, as [map](../map/map.md) does, 8 bytes a slot (a capacity
of 10^9 takes 8 GiB before the first `put`): a capacity whose buckets the managed heap cannot give ends the process
as every refused managed allocation ends it ([collector](../../core/collector/README.md#the-memory-limit)). With a
weight function the map starts at 16 buckets and grows with what is put, so a weighted cache of `SIZE_MAX` is
bounded by nothing a program can put.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <type_traits>

using namespace sgcl;
using namespace std::chrono_literals;

struct Session {
    int user;
};

struct Service {
    concurrent::cache<string, string> tokens{1000, 5min};  // a member of a managed object
};

int main() {
    concurrent::cache<int, tracked_ptr<Session>> sessions(10000);  // no expiry
    tracked_ptr service = make_tracked<Service>();
    concurrent::cache<string, int> precise(100, {}, 16);  // sixteen entries per eviction

    println("{} {} {}", sessions.capacity(), sessions.ttl() == 0s, sessions.sample_size());
    println("{} {}", service->tokens.capacity(), service->tokens.ttl() == 5min);
    println("{}", precise.sample_size());
    println("{}", std::is_copy_constructible_v<concurrent::cache<int, int>>);
}
```

Output:

```text
10000 true 8
1000 true
16
false
```

## See also

- [put](put.md): inserts a value, and evicts down to the capacity
- [sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>](README.md)
