[sgcl](../../README.md) › [concurrent](../README.md)

# sgcl::concurrent::sorted_set\<Key, Compare\>

```cpp
#include <sgcl/concurrent/sorted_set.h>   // or <sgcl/concurrent.h>

namespace sgcl::concurrent {
    template<class Key, class Compare = sgcl::less<Key>>
    class sorted_set {
    public:
        using families = sgcl::families<family::associative<Key>>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::concurrent::sorted_set<Key, Compare>` is a lock-free sorted set shared by any number of threads: the skip
list of [sorted_map](../sorted_map/README.md) with the key as the element, the structure Java's `ConcurrentSkipListSet` is.
The bottom level is a sorted singly linked list holding every key; each node also stands in a random number of the
levels above, a quarter of the nodes of one level in the next, so that a search descends from the top level in
logarithmic time and finishes on the bottom list, which alone decides what the set holds. An erased node is marked
by a marker node linked after it at each of its levels, and unlinked by the next insertion or erasure whose search
passes it; no node is reused while a thread holds it, so there is no ABA and no reclamation scheme
([README: Lock-free containers](../README.md#lock-free-containers)).

What differs from `std::set`: the interface has its names, with forward iterators valid whatever the other threads
do, a `size()` that counts in linear time, and keys destroyed by the collector once nothing holds their node, not
at the erase. The keys are const, as in `std::set`: `iterator` and `const_iterator` are one type. `insert` of a key
searches once and builds the node only when the key is absent. Go's library has no sorted set for many
goroutines.

## Rules

- The container holds the head node, a sentinel of the maximum height and no key, by a `tracked_ptr`, and the number of
  levels in use. Its iterators hold their node by a `tracked_ptr`.
- Every member function may be called from any thread at any time. `insert`, `emplace`, `erase` and `clear` are
  lock-free and linearizable: an insertion takes effect at the compare-exchange that links the node into the
  bottom list, an erasure at the one that marks it there. `find`, `contains`, `count`, `lower_bound` and
  `upper_bound` are lock-free and write nothing of the set: a read of a link is made again while another thread
  changes that very link ([How it works](#how-it-works)). Nothing waits.
- Iteration is weakly consistent, as Java's: an iterator is valid whatever the other threads do, it skips the keys
  erased since it passed them, and it may or may not see the ones inserted meanwhile. The key an iterator
  addresses stays alive for as long as the iterator does, erased or not.
- An iterator on an erased key may keep more than its own node: keys that lay after it in key order and were
  erased after it stay alive with it until the iterator goes, at most all of those, each a node and a marker per
  level ([How it works](#how-it-works)). A program that keeps a position across a stream of erasures keeps the key
  and takes a new iterator ([find](find.md), [lower_bound](lower_bound.md), [upper_bound](upper_bound.md)) when it
  needs one: a search is all it costs. Erasures that all lie before the held key in key order add nothing; `end()`
  holds nothing.
- A key is destroyed by the collector with its node, once nothing holds the node: not at the erase, which other
  threads may be reading it across ([Containers](../../core/README.md#containers)).
- A `tracked_ptr` may not address a key or a node ([The rules](../../core/README.md#the-rules), 4); an iterator holds
  the node, and a reference or a raw pointer to a key is valid while an iterator holds its node or the key is in
  the set.
- Non-copyable, non-movable: a shared structure has one place.

## How it works

A lookup descends from the top level in use, along each level while the keys are less than the one sought,
stepping over the erased nodes it meets and unlinking none, down to the bottom list. Each link is read as an
[atomic](../../core/atomic.md) load reads one: the word, the thread's hazard pointer set to it, the word again, until
the two reads agree. A writer that changes that very link between the two reads sends the read round again, so a
lookup is lock-free, not wait-free: some thread always makes progress, but a lookup is held up for as long as
writers keep changing the link it stands on. It writes nothing of the set, no link and no node; what it writes is
the thread's own hazard pointer, set and cleared per load, and the write barrier of each pointer it copies, which
may store the state of the node it reads and raise the flag of its page
([Pointers and the write barrier](../../../garbage_collector/how-it-works.md#pointers-and-the-write-barrier)).

An erasure marks the node at each of its levels, from the top down, by linking a marker after it that holds the
node that followed it at that level then; from then on the erased node's links never change, so that a search
standing on it goes on without a restart, while the unlinking moves the predecessors' links past it. Whatever holds
an erased node, an iterator or a reader's copy of a pointer, therefore holds what those frozen links reach: the node
that followed it at each level when that level was marked, and, for each of those erased in turn, its own followers
of that moment, and so on. Along the bottom level the chain stops at the first node still in the set; along an
upper level the frozen link of a tall node may jump over live nodes to a later tall one, and the chain goes on from
there, so how far it reaches depends on the nodes' random heights. Every node kept lies after the held one in key
order and was erased after it (with other threads erasing at the same time: or was marked and not yet unlinked when
the held one was erased), so at most those keys are kept, a node and a marker per level each. A node inserted
later between the held one and the node that followed it when it was erased is never reached through it; one
inserted further on is kept like the others once it is erased. The keys before the held one in key order are not
kept.
Measured on a set of the keys 0 to 99 with an iterator held at 50, then 4000 steps of an erasure and an insertion:
with the erasures moving upward (erase `i`, insert `i + 100`), which reach the bound whatever the heights, 4050
keys are alive while the iterator is held, 50 to 4099, and 100 once it is let go of; with the erasures moving
downward (erase `99 - i`, insert `-1 - i`), 101, the 100 in the set and 50. The first full collection after the
iterator goes frees what it kept.

## Template parameters

| Parameter | Description |
|---|---|
| `Key` | The type of the keys, the elements of the set, ordered by `Compare`. A key in the set is never changed. |
| `Compare` | A strict weak ordering of the keys, [sgcl::less](../../core/less/README.md)`<Key>` by default, `char` keys in unsigned order (`std::less<char>` for the platform's). When it declares `is_transparent` (as `std::less` of a [string](../../core/string/README.md) does), the lookups and `erase` take a key of another type. Its call must be noexcept: one that is not is rejected at compile time, but for the function objects of `std` (`std::hash`, `std::equal_to`, `std::less`, …), taken as they are. |

## Member types

| Type | Definition |
|---|---|
| `key_type` | `Key` |
| `value_type` | `Key` |
| `key_compare` | `Compare` |
| `size_type` | `size_t` |
| `difference_type` | `ptrdiff_t` |
| `iterator` | a forward iterator over `const Key`, holding its node by a `tracked_ptr` |
| `const_iterator` | the same type as `iterator` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](sorted_set.md) | constructs an empty set, or one built at once from a range or a list |
| `(destructor)` | leaves the nodes, and the keys in them, to the collector |

#### Iterators

| Function | Description |
|---|---|
| [begin, cbegin](begin.md) | an iterator to the first key |
| [end, cend](end.md) | an iterator past the last key |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether the set holds a key |
| [size](size.md) | counts the keys |

#### Modifiers

| Function | Description |
|---|---|
| [clear](clear.md) | erases every key there is |
| [insert](insert.md) | inserts a key, with one search, or the keys of a range |
| [emplace](emplace.md) | constructs a key in a node of its own and inserts it unless the set holds it |
| [erase](erase.md) | erases a key, or the one an iterator addresses |

#### Lookup

| Function | Description |
|---|---|
| [count](count.md) | the number of keys equivalent to a key, 0 or 1 |
| [find](find.md) | finds a key |
| [contains](contains.md) | checks whether the set holds a key |
| [lower_bound](lower_bound.md) | the first key not less than a key |
| [upper_bound](upper_bound.md) | the first key greater than a key |

#### Observers

| Function | Description |
|---|---|
| [key_comp](key_comp.md) | the comparison of the keys |

## Complexity

- `find`, `contains`, `count`, `lower_bound`, `upper_bound`: logarithmic in the size, expected (the heights are
  random).
- `insert`, `emplace`, `erase`: logarithmic in the size, expected, plus a search again after each compare-exchange
  lost to another thread.
- `begin`, `empty`, an iterator's `++`: constant, plus the erased nodes not unlinked yet. `size`, `clear`: linear.
- The constructors from a range or a list: the sort of the keys, then a store per link, a memory fence per node and no search.

A node is allocated per key and a marker per level of an erased node. The set measures as the map does: 314 ns per
lookup on one thread, 26 at sixteen threads against 219 for `std::set` under a mutex
([Benchmarks: Concurrent containers](../benchmarks.md#concurrent-containers)).

## Iterator invalidation

| Operations | Invalidated |
|---|---|
| all, in any thread | never |

An iterator holds its node by a `tracked_ptr`: the node, and the key in it, live for as long as the iterator does,
and once the key is erased so may keys that lay after it and were erased after it, at most all of those
([Rules](#rules)). After the key is erased the iterator still reads it, and `++` steps to the next key not erased.
`end()` holds no node.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// Timestamps from many threads, read back in order while they arrive
int main() {
    concurrent::sorted_set<long> stamps;
    vector<thread> threads;
    for (int t : range(4)) {
        threads.emplace_back([&, t] {
            for (long i : range(1000L)) {
                stamps.insert(i * 4 + t);
            }
        });
    }
    long walks = 0, disorder = 0, last = -1;
    while (last < 3999) {  // walks while the writers are at it, until one sees the greatest stamp
        last = -1;
        for (long s : stamps) {  // sorted at every walk, whatever the writers are doing
            disorder += s <= last;
            last = s;
        }
        ++walks;
    }
    for (auto& th : threads) {
        th.join();
    }
    println("{} stamps, {} out of order; from 1000: {}", stamps.size(), disorder,
            *stamps.lower_bound(1000));
    println("{} walks", walks);
}
```

Sample output:

```text
4000 stamps, 0 out of order; from 1000: 1000
1034 walks
```

## See also

- [sorted_map](../sorted_map/README.md): the same skip list with a mapped value
- [set](../set/README.md): the lock-free hash set, unordered, a lookup in a few steps
- [sorted_set](../../core/sorted_set/README.md): the sequential set with the whole interface of `std::set`
- [README: Lock-free containers](../README.md#lock-free-containers)
- [concurrent::family::associative](../family/associative.md): the family of the lock-free maps and sets
