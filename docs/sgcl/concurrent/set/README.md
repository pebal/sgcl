[sgcl](../../README.md) › [concurrent](../README.md)

# sgcl::concurrent::set\<Key, Hash, KeyEqual\>

```cpp
#include <sgcl/concurrent/set.h>   // or <sgcl/concurrent.h>

namespace sgcl::concurrent {
    template<class Key, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>>
    class set {
    public:
        using families = sgcl::families<family::associative<Key>>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::concurrent::set<Key, Hash, KeyEqual>` is a lock-free hash set shared by any number of threads: the
split-ordered list of Shalev and Shavit under [map](../map/README.md), which has the account of the algorithm, with
the key as the element. Every key sits in one sorted singly linked list ordered by the bit reversal of its hash, and
an array of buckets points into the list at dummy nodes; the buckets in use double as the keys outnumber them and
fall as the keys fall below a quarter of them, the array doubles with them and never shrinks, and no node moves, an
old array left to the collector once nothing walks it ([README: Lock-free containers](../README.md#lock-free-containers)).

What differs from `std::unordered_set`: the interface has its names, restricted to what a lock-free set can offer
(`find`, `contains`, `count`, `insert`, `emplace`, `erase`, `clear`, `size`, `empty`, `bucket_count`, `reserve`,
iteration); there are no node handles and no iteration of one bucket. The elements are const, as in
`std::unordered_set`; an erased one is destroyed by the collector, not at the erase. What differs from Java's
`ConcurrentHashMap.newKeySet()`: no operation takes a lock, and `insert` is the set's own, searching once and
building the element only for a key that is absent. Go's library has no set.

## Rules

- The container holds its bucket array, its head node and its counters by `tracked_ptr`s; the counters are a
  managed object of the set's own, never shared ([How it works](#how-it-works)). Its iterators hold their node by a
  `tracked_ptr`, and an iterator that `begin` made also the bucket array it began with.
- Every member function may be called from any thread at any time, concurrently with any other. `find`, `contains`
  and `count` are lock-free, not wait-free: a word a lookup follows is read again while another thread changes that
  very word ([How it works](#how-it-works)); `insert`, `emplace` and `erase`
  are lock-free and linearizable, an insertion at the compare-exchange that links its node into the list, an erasure
  at the one that marks it. Nothing waits but `reserve`, which may spin while another thread doubles the array.
- The count of the elements is striped over cache lines (Java's `LongAdder`): `size()` is the sum, a snapshot of no
  particular moment under concurrent modification, exact once the threads are quiet. The buckets in use, which
  `bucket_count()` returns, double once the elements outnumber them (a load factor of one), by the insertion that
  notices, and the array with them once they fill it; `reserve` makes them up front. They fall once the elements
  fall below a quarter of them, by the erasure that notices, never below the floor: the buckets the constructor was
  given (16 by default), or the most `reserve` asked for. The array never shrinks: it keeps the slots of its peak.
- An element is destroyed by the collector with its node, once nothing holds the node: not at the erase, which other
  threads may be reading it across. The element an iterator addresses stays alive as long as the iterator, erased or
  not.
- A bucket in use gets its dummy on its first use and keeps it while it is in use. The dummy of a bucket no longer
  in use is taken out of the list, marked and unlinked as an erased key is, by the next insertion, erasure or
  traversal that passes it, and the bucket, back in use, gets a fresh one: the memory of a peak goes back to the
  collector as those operations pass, but for the array's slots.
- The bucket of a key is the low bits of its hash, and `std::hash` of an integer is the integer itself (in libc++
  and libstdc++; of a pointer, the address, in libstdc++): keys with nothing in their low bits (multiples of a power
  of two, aligned addresses) crowd into a few buckets and want a hash that mixes; keys whose low bits vary are best
  left as they are ([map: Rules](../map/README.md#rules)).
- Non-copyable, non-movable: a shared structure has one place.

## How it works

The buckets in use follow the keys as the map's do ([map: How it works](../map/README.md#how-it-works)). An erasure
that brings its stripe's count to a multiple of `bucket_count() / 128`, 16 at least, and finds the keys fewer than a
quarter of the buckets in use, above the floor, lowers them to the largest power of two at most four times the keys:
one word, with no walk and no allocation. The array never shrinks: it keeps the slots of its peak, 8 bytes each, and
a set that cannot afford them makes a new set for what it keeps. The dummies of the buckets given up are dead, and
the next insertion, erasure or traversal that passes one takes it out, marked and unlinked as an erased key is and
its slot let go of, each once: no key moves, no erasure walks the list, a chain of erasures costs the list once more
in all, and the dummies of a peak go back to the collector by whole pages as the passes go. A bucket back in use gets
a fresh dummy. Each word a lookup follows, the array's, the bucket's slot and every link, is read as an atomic load
reads one, again while another thread changes that very word between the load's two reads, so a lookup is lock-free,
not wait-free. A lookup writes nothing of the set but the dummy of a bucket without one (beside the collector's
words, the thread's own hazard pointer and the barrier of the pointers it copies), and one that has passed a small,
fixed number of dead dummies on its way to the key takes them out after its answer. A set that will fill again keeps
a floor through [reserve](reserve.md) or the constructor's count, below which the buckets in use never fall;
[sorted_set](../sorted_set/README.md) has no array and no dummies, at the price of lookups logarithmic in the size. A
search that began from a dummy already taken out takes the bucket's fresh dummy and searches again, unseen by the
program.

`begin` and `empty` walk from a start the set keeps, the dummy of a bucket before which no key lies, not from the
head of the list, as the map's do; [clear](clear.md) walks from the head and takes out the dead dummies before the
start, which their walks never pass. An insertion before the start moves it back to its own bucket before it
returns; a walk that has passed more than a small, fixed number of dummies moves it forward to the last dummy before
the first key, after checking that no insertion came in before that dummy meanwhile; an erasure leaves it where it
is.

So a call costs the dummies and erased nodes between the start and the first key: the dummies of the buckets in
use there, and the dead ones not yet taken out, which the call takes out, once; the first call after a chain of
erasures pays the dead dummies the chain left there, and the calls after it none of them. While nothing is inserted
before the start, that is constant amortized over the erasures: the dummies of the buckets that erasures emptied are
walked by the call that moves the start past them and not by the calls after it, and
`while (!s.empty()) s.erase(s.begin())` is linear in the keys. A key inserted before the first key and erased again
leaves the start at its bucket, so under such churn the next call is linear in the dummies between the lowest bucket
inserted into since the last call and the first key, at most the buckets in use once the dead dummies there are
out. A lowering leaves at most four times the keys its erasure saw, but the erasures after a stripe's last look
lower nothing until a later one, so once the erasures stop the buckets in use are at most about eight times the
keys, about a thousand while they are few, or the floor ([map: How it works](../map/README.md#how-it-works)); on a
set emptied by [clear](clear.md), at the default floor of 16, at most those 16 dummies, whatever the peak was.

The price of the start: every insertion reads the start once after its link, and writes it only when its node lies
before it or a walk is moving it; `empty` and `begin`, the `const` forms included, may write that one word when they
move it; they take out the dead dummies they pass, a marker allocated for each; and the first call after the array
doubled, or after the start bucket's dummy was taken out, may set the start bucket's slot, making the bucket's
dummy, as the first lookup in a bucket does. Calls that run at the same moment may each walk a stretch before one of
them has moved the start. A full iteration passes every dummy after the start, linear in the keys, the buckets in
use and the dead dummies not yet taken out, which the steps of an iterator that `begin` made take out, once each (an iterator begun before the array
doubled takes out none: the array it holds was replaced);
an iterator that `find` or an insertion returned steps past them and leaves them.

The count of the keys is the map's: 17 cache lines, 16 cells on lines of their own and a line of the set's rarely
written words (2176 bytes with lines of 128), a managed object of the set's own that only its constructors set. A set
keeps no plain memory, and all it holds is counted by the collector's trigger ([map: How it
works](../map/README.md#how-it-works), with the figures measured on a map).

## Template parameters

| Parameter | Description |
|---|---|
| `Key` | The type of the elements: any object type that `Hash` hashes and `KeyEqual` compares. |
| `Hash` | A function object returning the `size_t` hash of a key. Its call must be noexcept: one that is not is rejected at compile time, but for the function objects of `std` (`std::hash`, `std::equal_to`, `std::less`, …), taken as they are. With `is_transparent` declared, as by `KeyEqual`, the lookups and `erase` take a key of another type. `std::hash` of an integer, an enumeration, a pointer or a `std::string` is not keyed: which keys share a bucket can be worked out outside the process, so keys a peer chooses (ids, numbers read from the network) take a keyed `Hash`, one over [hash::siphash](../../hash/siphash/README.md) with a key drawn once; a [string](../../core/string/README.md) key is keyed already. |
| `KeyEqual` | A function object comparing two keys for equality, consistent with `Hash`. Its call must be noexcept: one that is not is rejected at compile time, but for the function objects of `std` (`std::hash`, `std::equal_to`, `std::less`, …), taken as they are. |

## Member types

| Type | Definition |
|---|---|
| `key_type` | `Key` |
| `value_type` | `Key` |
| `size_type` | `size_t` |
| `difference_type` | `ptrdiff_t` |
| `hasher` | `Hash` |
| `key_equal` | `KeyEqual` |
| `iterator` | a forward iterator over `const Key` that holds its node, `std::forward_iterator` |
| `const_iterator` | the same type as `iterator` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](set.md) | constructs the set |
| `(destructor)` | frees the counters; leaves the nodes, the elements in them and the bucket array to the collector |

#### Iterators

| Function | Description |
|---|---|
| [begin, cbegin](begin.md) | an iterator to the first element of the list |
| [end, cend](end.md) | an iterator past the last element |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether the set holds an element |
| [size](size.md) | the number of elements, the sum of the striped counts |

#### Modifiers

| Function | Description |
|---|---|
| [clear](clear.md) | erases every element there is |
| [insert](insert.md) | inserts a key, or the keys of a range, unless the key is there |
| [emplace](emplace.md) | constructs a key in place unless it is there |
| [erase](erase.md) | erases a key, or the element at an iterator |

#### Lookup

| Function | Description |
|---|---|
| [count](count.md) | the number of elements equal to a key, 0 or 1 |
| [find](find.md) | an iterator to the element equal to a key |
| [contains](contains.md) | checks whether the set holds a key |

#### Bucket interface

| Function | Description |
|---|---|
| [bucket_count](bucket_count.md) | the number of buckets in use |

#### Hash policy

| Function | Description |
|---|---|
| [reserve](reserve.md) | grows the bucket array for a number of elements and keeps that many buckets in use |

#### Observers

| Function | Description |
|---|---|
| [hash_function](hash_function.md) | a copy of the hash function |
| [key_eq](key_eq.md) | a copy of the equality of the keys |

## Complexity

- `find`, `contains`, `count`: constant on average, the walk from the bucket's dummy over the elements of the
  bucket, one on average at a load factor of one; linear in the size when every key falls into one bucket. After the
  buckets in use fell, plus the dead dummies between the bucket's dummy and the key not yet taken out, which a lookup
  that has passed a small, fixed number of them takes out after its answer.
- `insert`, `emplace`, `erase`: the same search, then one compare-exchange; an insertion also reads the start of the
  walks, and writes it only when it lies past the key's bucket or a walk is moving it; an insertion that doubles the
  array copies its slots, amortized constant; an erasure that lowers the buckets in use writes one word. The dummies
  of the buckets given up are taken out by the operations that pass them, each once, so a chain of erasures costs
  the list once more in all and no erasure walks it.
- `size`, `bucket_count`: constant. `empty`, `begin`: the dummies and erased nodes between the start and the first
  element; constant amortized over the erasures while nothing is inserted before the start, and after keys inserted
  before the first element and erased again, linear in the dummies from the lowest such key's bucket to the first
  element, at most the buckets in use; plus, once, the dead dummies there not yet taken out, those of the peak at
  most ([How it works](#how-it-works)). A full iteration: linear in the elements, the buckets in use and the dead
  dummies not yet taken out. `clear`: linear in the elements and the dummies, those of the peak not yet taken out
  included.

A node is allocated per element and one per bucket used, and a marker per element erased and per dummy taken out;
the array keeps the slots of the peak, 8 bytes each. The set is not measured on its own: it is the table of the map, whose numbers are on
[Benchmarks: Concurrent containers](../benchmarks.md#concurrent-containers).

## Iterator invalidation

An iterator is never invalidated: it holds its node by a `tracked_ptr`, whatever the other threads insert or erase,
whether the array doubles or the buckets in use fall. An iterator to an erased element still reads it, and its increment goes on
to the elements after it in the list. Iteration is weakly consistent, as Java's: it skips the elements erased since
it passed them and may or may not see the ones inserted meanwhile.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::set<int> claimed;
    atomic<int> wins = 0;
    vector<thread> threads;
    for (int t : range(8)) {
        threads.emplace_back([&] {
            for (int id : range(10000)) {
                wins += claimed.insert(id).second;  // exactly one thread claims each id
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    println("{} claims, {} ids", wins.load(), claimed.size());
}
```

Output:

```text
10000 claims, 10000 ids
```

## See also

- [map](../map/README.md): the same table with a value under each key, and the account of the algorithm
- [sorted_set](../sorted_set/README.md): the set in key order, a skip list
- [weak_set](../weak_set/README.md), [intern](../intern/README.md): the sets over this table that hold their objects
  weakly
- [set](../../core/set/README.md): the sequential set
- [README: Lock-free containers](../README.md#lock-free-containers), [README: The rules](../README.md#the-rules)
- [concurrent::family::associative](../family/associative.md): the family of the lock-free maps and sets
