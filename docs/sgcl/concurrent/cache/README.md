[sgcl](../../README.md) › [concurrent](../README.md)

# sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>

```cpp
#include <sgcl/concurrent/cache.h>   // or <sgcl/concurrent.h>

namespace sgcl::concurrent {
    template<class Key, class T, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>>
    class cache;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::concurrent::cache<Key, T, Hash, KeyEqual>` is a key-value cache shared by any number of threads, bounded by a
capacity (a number of entries) and, if asked, by a time to live, evicting the entries least recently used: what
Guava's `Cache` and Caffeine are in Java (the standard libraries of Go and Java have none, and everybody writes one),
and the concurrent counterpart of the LRU cache that [ordered_map](../../core/ordered_map/README.md) gives in two
lines to one thread. It is built over [concurrent::map](../map/README.md), the split-ordered hash map, so that a
`get` that finds its entry fresh is the map's lock-free search and nothing else that is shared: no lock, no list to
relink, no counter every thread writes.

An exact LRU keeps its entries on a list and moves one to the front on every access, which is a write to a shared
structure on every hit, the one thing a cache read by many threads cannot afford (Caffeine's lesson, and the
reason it buffers its reads); so the order here is approximated, the way Redis approximates it. Every entry keeps
a stamp of its last access: the value of a clock that the cache's insertions tick, a counter `put` advances and
`get` reads. A hit stores the current tick into its entry, one relaxed store, and only when the tick differs from
the one already there, so the line of an entry read over and over stays shared between the cores. When an
insertion takes the size past the capacity, the thread that inserted evicts by sampling: it walks `sample` entries
on from where its last walk ended (a cursor per stripe of threads, so that threads evicting at once walk different
stretches of the map's list), erases the stale ones on the way, and erases the oldest stamp among the rest; and
again, until the size is at the capacity.

The ticks are exactly as fine as the evictions need. Two entries used between the same two insertions are equally
recent; an entry put is as recent as the uses just before it and older than any use after; an entry untouched over
the last *n* insertions is *n* ticks old. With the default sample of 8 the entry evicted is older than seven others
at least, so what survives is what was used since most of the cache was inserted, which is what LRU is for: a
working set read over and over survives a stream of entries read once, and a cache of two behaves exactly as the
list would ([put](put.md)). Sampling more approximates the list closer at a longer eviction;
`ordered_map` under a mutex is the one to reach for when the order has to be exact.

The value lives in the map's node, copied in by `put` and never modified there; a `put` on a key already present puts
the new value in a box of its own that the entry points to, so there is no moment of absence and a `get` in flight
reads the old value whole, at one load more on the gets of that entry. A value is copied out, because the entry may
be evicted by another thread the moment after, so the natural payload is a `tracked_ptr` or a
[string](../../core/string/README.md), one word each. Two threads that miss the same key in
[get_or_compute](get_or_compute.md) both compute it, and neither waits for the other; [get_or_load](get_or_load.md),
with [sgcl/async.h](../../async/README.md), is Guava's and Caffeine's `get(key, loader)` for tasks: one load per key
at a time, the other callers of the key waiting for it without a thread, and with `refresh_after` an entry past it
handed out at once and loaded again in the background (Caffeine's `refreshAfterWrite`, HTTP's
stale-while-revalidate).

With a weight function in the [options](../cache-options.md) the capacity is a weight, not a number of entries:
Caffeine's `maximumWeight` and Ristretto's cost, the bytes of a response or of an image whatever the number of
entries. Each entry keeps its weight beside its value and the cache the total on a line of its own, an unsigned word:
a put counts its weight in before it links its entry, an erasure takes it off, a replacement takes off the weight it
replaced, and the evictions run while the total is past the capacity. An entry heavier than the whole capacity is not
put at all: [put](put.md), [get_or_compute](get_or_compute.md) and [get_or_load](get_or_load.md) erase the entry
already under its key, if there is one, its weight given back, and touch nothing else, and the two that make the
value still return it to their caller. Put, it would be the newest entry and the last the evictions reach, so they
would empty the cache before it went. An entry of exactly the capacity is put, and evicts every other. The check is
one comparison on the weighted path, once the weight is known. Every weight counted is at most the capacity and no
addition passes the word's range, so the total never wraps: [weight](weight.md) is at most the capacity once the
calls that changed it have returned. A `put` or `get_or_compute` that finds no room left in the total's word (the
total past 2^63, far above any capacity, which only threads counting the largest weights at once reach) evicts, or
retries until the total has room, which the threads that hold counts make as they link their entries and evict or give
their weight back; one thread alone never retries there. Without a weight function the cache counts entries as before
and touches no weight.

The capacity in effect is at most `INT64_MAX` (2^63 − 1): a larger one asked, `SIZE_MAX` among them, is taken as that
bound, never refused, and [capacity](capacity.md) returns the value in effect. A weighted cache's map starts at 16
buckets and grows with what is put, so for it `SIZE_MAX` is a bound nothing a program puts can reach. An unweighted
cache's map is made for its capacity when the cache is built, a power of two of buckets at least the capacity, 8
bytes a slot, before the first `put`: a capacity of 10^9 takes 8 GiB of slots, and a capacity no memory holds ends
the process when that managed allocation is refused, as every refused managed allocation ends it, long before the
bound of `INT64_MAX` could matter.

## Rules

- Every member function may be called from any thread at any time. `get` writes nothing shared but the stamp of the
  entry it hit, when it changed, and what the map's lookup writes ([map::find](../map/find.md)), and on a fresh entry
  or none it is lock-free: the map's search, then the entry's value by an atomic load, read again while a `put`
  replaces it; on a stale entry its erasure is lock-free without a weight function and waits as below with one.
  Without a weight function `put`, `get_or_compute` and `erase` are lock-free: the map's `try_emplace` or `erase`,
  and the eviction the insertion owes, a walk of `sample` entries and an erasure per entry over the capacity; nothing
  waits. With a weight function two things wait. A replacement or an erasure of a key's entry (a `put` over an entry
  already there, a `get_or_compute` over a stale one, `erase`, every eviction, a `get` that finds its entry stale)
  waits while another thread changes that entry: a few loads and stores under the entry's own lock. A thread that
  finds the lock held spins with the exponential backoff (`config::backoff_max`) for about 2 ms of a core at most,
  then parks on the lock until the holder's unlock wakes it: with more threads than cores on one key, a holder taken
  off its processor costs each waiter that spin and no more. And a `put` or `get_or_compute` that finds no room in
  the total's word, past 2^63, evicts or retries until the total has room (above).
- `size()` is exact (the cache's own count, one word) and at most the capacity once the `put`s have returned; while
  several threads insert at once it may pass the capacity by the number of them, each on its way to evict. The
  count is one word every insertion and erasure writes, the tick another, each on a cache line of its own: the two
  shared writes of a `put`; a `get` reads the line of the tick.
- With a time to live an entry put more than `ttl` ago is absent: a `get` that finds it stale erases it and misses,
  `get_or_compute` computes it again, and an eviction pass erases every stale entry it walks past before it looks for
  the oldest. A `put` renews the entry: its time runs from the last `put`, not from the last `get`. The clock is
  [sgcl::clock](../../core/clock/README.md), the steady clock or the
  [manual_clock](../../async/manual_clock/README.md) while one is installed, so that a test moves a time to live on
  without sleeping; it is read only when there is a time to live.
- The value is copied in on `put` and out on `get`, so `T` is copy-constructible (a `static_assert` says so); a
  `put` of an rvalue moves it only into the box of a replacement.
- An entry evicted or erased is destroyed by the collector with its node, once nothing holds it: not at the erasure,
  which other threads may be reading it across ([README: Lock-free containers](../README.md#lock-free-containers)).
  The cursors hold the node each stripe's last walk ended at, so an entry erased under a cursor lives on until that
  stripe's next eviction; `clear()` lets go of them.
- Non-copyable, non-movable: a shared structure has one place.

## Template parameters

| Parameter | Description |
|---|---|
| `Key` | The type of the keys: hashed by `Hash`, compared by `KeyEqual`, copied into the node of its entry. |
| `T` | The type of the values: copy-constructible. A `tracked_ptr` or a `string` is copied as one word. |
| `Hash` | The hash of the keys, `std::hash<Key>` by default. The bucket is the low bits of the hash: keys with nothing in their low bits want a hash that mixes ([concurrent::map](../map/README.md)). With `is_transparent` in both `Hash` and `KeyEqual` (as `std::hash` and `std::equal_to` of a `string` have it), `get` and `erase` take a key of another type and build no `Key` for the search. Its call must be noexcept: one that is not is rejected at compile time, but for the function objects of `std` (`std::hash`, `std::equal_to`, `std::less`, …), taken as they are. `std::hash` of an integer, an enumeration, a pointer or a `std::string` is not keyed: which keys share a bucket can be worked out outside the process, so keys a peer chooses (ids, numbers read from the network) take a keyed `Hash`, one over [hash::siphash](../../hash/siphash/README.md) with a key drawn once; a [string](../../core/string/README.md) key is keyed already. |
| `KeyEqual` | The equality of the keys, `std::equal_to<Key>` by default. Its call must be noexcept: one that is not is rejected at compile time, but for the function objects of `std` (`std::hash`, `std::equal_to`, `std::less`, …), taken as they are. |

## Member types

| Type | Definition |
|---|---|
| `key_type` | `Key` |
| `mapped_type` | `T` |
| `hasher` | `Hash` |
| `key_equal` | `KeyEqual` |
| `size_type` | `size_t` |
| `clock` | `sgcl::clock`: the steady clock, or the manual clock while one is installed |
| `duration` | `clock::duration`, the steady clock's; every `std::chrono::duration` of whole units converts to it |
| `time_point` | `clock::time_point` |
| [options](../cache-options.md) | the time to live, the refresh, the sample and the weight function, for the second constructor |

## Member objects

| Constant | Value | Description |
|---|---|---|
| `DefaultSample` | `8` | the number of entries an eviction looks at when the constructor is given none, `static constexpr unsigned` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](cache.md) | constructs an empty cache of a capacity, a time to live and a sample, or of a capacity and its options |
| `(destructor)` | leaves the map, its entries and the counters to the collector |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether the cache holds an entry |
| [size](size.md) | the number of entries |
| [capacity](capacity.md) | the number of entries the cache keeps, or their weight |
| [weight](weight.md) | the weight of the entries, or their number |

#### Modifiers

| Function | Description |
|---|---|
| [put](put.md) | inserts or replaces the value of a key, and evicts down to the capacity |
| [erase](erase.md) | erases the entry of a key |
| [clear](clear.md) | erases every entry |

#### Lookup

| Function | Description |
|---|---|
| [get](get.md) | a copy of the value of a key, or nothing |
| [get_or_compute](get_or_compute.md) | the value of a key, computed and put when it is absent or stale |
| [get_or_load](get_or_load.md) | the value of a key, loaded by a task once per key when it is absent or stale, and refreshed |

#### Statistics

| Function | Description |
|---|---|
| [hits](hits.md) | the number of gets that found a value |
| [misses](misses.md) | the number of gets that found none |

#### Observers

| Function | Description |
|---|---|
| [ttl](ttl.md) | the time to live, zero for none |
| [refresh_after](refresh_after.md) | the age past which get_or_load loads an entry again, zero for none |
| [sample_size](sample_size.md) | the number of entries an eviction looks at |
| [hash_function](hash_function.md) | a copy of the hash function |
| [key_eq](key_eq.md) | a copy of the equality of the keys |

## Complexity

- `get`: constant on average, the map's search, then the entry's box and stamp, the tick and the thread's stripe
  ([Benchmarks: The cost of a cache operation](../benchmarks.md#the-cost-of-a-cache-operation): 58 ns a hit on one
  thread over 100,000 entries, 17 ns across four, nothing shared being written).
- `put`: constant on average for the insertion or the replacement; at capacity, plus the eviction, a walk of
  `sample` entries and an erasure (740 ns at capacity on one thread, the same page).
- `get_or_compute`: a `get`; on a miss, the call of `f` and a `put`.
- `get_or_load`: a `get` and a task's frame; on a miss, the in-flight table's insertion, the load and a `put`.
- `erase`: constant on average. `clear`: linear in the number of entries.
- `size`, `capacity`, `ttl`, `sample_size`: constant. `hits`, `misses`: the sum of 16 stripes.

Against an exact LRU (`std::unordered_map` and a `std::list` under a mutex) the cache is twice as slow on one
thread and six times as fast from four threads up
([Benchmarks: The single-producer queue and the cache](../benchmarks.md#the-single-producer-queue-and-the-cache)).

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Document {
    string name;
    int size;
};

// A cache of documents in front of a slow load, shared by the worker threads through one
// managed object: the hundred most recently read, none older than ten minutes
struct Server {
    concurrent::cache<string, tracked_ptr<Document>> documents{100, std::chrono::minutes(10)};
};

static root_ptr<Server> server = make_tracked<Server>();  // a global: a root

tracked_ptr<Document> load(const string& name) {  // the slow part
    return make_tracked<Document>(name, int(name.size()));
}

int main() {
    vector<thread> threads;
    for (int t : range(4)) {
        threads.emplace_back([t] {
            for (int i : range(10000)) {
                // fifty documents, read over and over
                string name = "doc" + to_string((i * 7 + t) % 50);
                server->documents.get_or_compute(name, [&] { return load(name); });
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    auto& documents = server->documents;
    println("{} documents cached, {} hits, {} misses", documents.size(), documents.hits(),
            documents.misses());

    if (auto doc = documents.get("doc7")) {  // a literal: no string made for the lookup
        println("{} is {} characters", (*doc)->name, (*doc)->size);
    }
}
```

Sample output:

```text
50 documents cached, 39904 hits, 96 misses
doc7 is 4 characters
```

## See also

- [concurrent::map](../map/README.md): the map underneath and its rules
- [ordered_map](../../core/ordered_map/README.md): the exact LRU cache in two lines for one thread
- [copy_on_write](../copy_on_write/README.md): a value read by every thread and replaced whole rather than looked up
  by key
- [README: Lock-free containers](../README.md#lock-free-containers), [core: The rules](../../core/README.md#the-rules)
