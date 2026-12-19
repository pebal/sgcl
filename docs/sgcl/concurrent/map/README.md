[sgcl](../../README.md) › [concurrent](../README.md)

# sgcl::concurrent::map\<Key, T, Hash, KeyEqual\>

```cpp
#include <sgcl/concurrent/map.h>   // or <sgcl/concurrent.h>

namespace sgcl::concurrent {
    template<class Key, class T, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>>
    class map
    : public mixin::lookup<map<Key, T, Hash, KeyEqual>> {
    public:
        using families = sgcl::families<family::lookup<pair<const Key, T>>>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::concurrent::map<Key, T, Hash, KeyEqual>` is a lock-free hash map shared by any number of threads: the
split-ordered list of Shalev and Shavit (*Split-Ordered Lists: Lock-Free Extensible Hash Tables*, 2006), the
structure that makes a resizable lock-free hash table possible, and the one whose resize is the reason for a
collector. Every element sits in one sorted singly linked list (Harris and Michael's, with marker nodes for the
deletions as in [sorted_map](../sorted_map/README.md)), ordered by the bit reversal of its hash; an array of buckets
points into that list at dummy nodes, one per bucket, made on the bucket's first use and inserted after the parent
bucket's dummy (the bucket's number with its highest bit cleared). In split order the elements of bucket *i* of *n*
follow its dummy and precede the dummy of the bucket that *i* splits into at *2n*, so doubling the buckets moves no
node: a doubled array gets the old slots copied and the rest made on use, the list stays what it was, and the old
array is garbage once nothing walks it. Using fewer buckets moves none either: the elements of a bucket given up
already lie after the dummy of the bucket that takes them in, and the dummies of the buckets given up leave the
list as an erased element does. In C++ without a collector those old arrays and dummies, and every node a walk may
be standing on, are exactly what a reclamation scheme has to guard; here they are nothing
([README: Lock-free containers](../README.md#lock-free-containers)).

What differs from `std::unordered_map`: the interface has its names, restricted to what a lock-free map can offer
(`find`, `contains`, `count`, `insert`, `emplace`, `try_emplace`, `erase`, `clear`, `size`, `empty`, `bucket_count`,
`reserve`, iteration, and `value_or` of the library's maps). There is no `operator[]`, no `at`, no
`insert_or_assign`, no node handles and no iteration of one bucket: each would hand out an element by reference
across a moment in which another thread may erase or replace it. An erased element is not destroyed at the erase but
by the collector, and the order of iteration is fixed by the hashes alone. What differs from Java's
`ConcurrentHashMap`: no operation takes a lock, an insertion included; `try_emplace` is its `putIfAbsent`, and there
is no `compute`. What differs from Go's `sync.Map`: the map is typed, and its keys and values are not boxed.

## Rules

- The container holds its bucket array, its head node and its counters by `tracked_ptr`s; the counters are a
  managed object of the map's own, never shared ([How it works](#how-it-works)). Its iterators hold their node by a
  `tracked_ptr`, and an iterator that `begin` made also the bucket array it began with.
- Every member function may be called from any thread at any time, concurrently with any other. `find`, `contains`,
  `count` and `value_or` are lock-free, not wait-free: a word a lookup follows is read again while another thread
  changes that very word ([How it works](#how-it-works)); `insert`, `emplace`,
  `try_emplace` and `erase` are lock-free and linearizable, an insertion at the compare-exchange that links its node
  into the list, an erasure at the one that marks it. Nothing waits but `reserve`, which may spin while another
  thread doubles the array.
- The map synchronizes its structure, not the values: an element is published complete by the link, but a value
  changed in place through an iterator while another thread reads it is a data race. A value that threads change
  after the insertion is an atomic, or a `tracked_ptr` to an object that synchronizes itself.
- The count of the elements is striped over cache lines (Java's `LongAdder`): `size()` is the sum, a snapshot of no
  particular moment under concurrent modification, exact once the threads are quiet. The buckets in use, which
  `bucket_count()` returns, double once the elements outnumber them (a load factor of one), by the insertion that
  notices, and the array with them once they fill it; `reserve` makes them up front. They fall once the elements
  fall below a quarter of them, by the erasure that notices, never below the floor: the buckets the constructor was
  given (16 by default), or the most `reserve` asked for. The array never shrinks: it keeps the slots of its peak.
- An element is destroyed by the collector with its node, once nothing holds the node: not at the erase, which other
  threads may be reading it across. The element an iterator addresses stays alive as long as the iterator, erased or
  not.
- A bucket in use gets its dummy on its first use and keeps it while it is in use; a bucket initialized by two
  threads at once during a doubling of the array may get two, which the list takes in its stride. The dummy of a
  bucket no longer in use is taken out of the list, marked and unlinked as an erased element is, by the next
  insertion, erasure or traversal that passes it, and the bucket, back in use, gets a fresh one: the memory of a
  peak goes back to the collector as those operations pass, but for the array's slots.
- The bucket of a key is the low bits of its hash. `std::hash` of an integer is the integer itself (in libc++ and
  libstdc++; of a pointer, the address, in libstdc++), so keys with nothing in their low bits (multiples of a power
  of two, aligned addresses) crowd into a few buckets whatever the size of the array: give such keys a hash that
  mixes. Keys whose low bits vary (ids, counters) are best left as they are: neighbouring keys keep neighbouring
  nodes, which a mixing hash would scatter (a find of a sequential key 25 ns against 60 mixed, measured).
- Non-copyable, non-movable: a shared structure has one place.

## How it works

The buckets in use are a count beside the array, a power of two between the floor and the array's slots: a key is
hashed into them, and [bucket_count](bucket_count.md) returns them. The operation that notices the load changes them.
An insertion looks when it brings its stripe's count to a multiple of `bucket_count() / 128` and, once the elements
outnumber the buckets in use, doubles them: one word while they are fewer than the array's slots, else the array,
copied by one thread at a time into one twice as long (another that finds a doubling under way goes on with its own
operation). An erasure looks when it brings its stripe's count to a multiple of the same number, 16 at least, and,
when the buckets in use are above the floor and the elements fewer than a quarter of them, lowers them to the
largest power of two at most four times the elements, never below the floor: one word, with no walk and no
allocation. After a doubling the load is a half, after a lowering between a quarter and a half, so the count moves
the other way only once the elements have halved since a doubling or doubled since a lowering: a map whose size
wavers keeps its buckets.

The array never shrinks: it keeps the slots of its peak, 8 bytes each, and a bucket back in use takes its slot
again. A program that cannot afford the slots of a peak makes a new map for what it keeps and leaves the old one to
the collector; one that will fill the map again sets the floor with [reserve](reserve.md) or the constructor's count
of buckets, and the buckets in use never fall below it, nor do their dummies leave.

The dummy of a bucket no longer in use is dead. It leaves the list as an erased element does, marked (a marker
allocated for it) and unlinked, its slot let go of, by the next insertion, erasure or traversal that passes it, each
dead dummy once, by whichever operation reaches it first: no erasure walks the list, and a chain of erasures costs
the list once more in all, spread over the operations after it. The dummies lie on pages of their own, so as the
passes go the pages that held the dummies of a peak return to the heap whole. A bucket back in use gets a fresh dummy
on its first use, as a bucket the array never had. Each word a lookup follows, the array's, the bucket's slot and
every link, is read as an atomic load reads one: the word, the thread's hazard pointer set to it, the word again,
until the two reads agree; a writer that changes that very word between the two reads (an insertion or an erasure at
that link, a doubling replacing the array, a dummy made or taken out in that slot) sends the read round again, so a
lookup is lock-free, not wait-free. A lookup writes nothing of the map but the dummy of a bucket without one, and
beside that only the collector's words, the thread's own hazard pointer and the barrier of the pointers it copies;
its walk from the key's bucket passes the dead dummies of the buckets that bucket took in, and a lookup that has
passed a small, fixed number of them takes them out after its answer, up to its key's place, lock-free, so that a
program that only looks up after a peak pays the dead dummies behind a key once: a find of an absent key right after
100 000 erasures took about half a microsecond before any traversal, 15 ns after (measured).
[sorted_map](../sorted_map/README.md) has no array and no dummies, at the price of lookups logarithmic in the size.

A change of the count stops no other thread, and a thread that read the count before it goes on with the count it
read. A search that stands on a dummy another thread takes out walks on along its link as it was when the dummy was
marked, as past an erased element; one that began from a dummy already taken out takes the bucket's fresh dummy and
searches again. None of it shows: an element present throughout a call is found by it.

`begin` and `empty` look for the first element of the list, and after many erasures, or a `clear`, the list is
mostly dummies with no element between them. A walk from the head would pass all of them on every call, so the map
keeps a start, the dummy of a bucket before which no element lies, and the two walk from there. An insertion
that links its node before the start moves the start back to its own bucket before it returns: every insertion reads
the start once after the link, and writes it only when its node lies before it or a walk is checking a move. A walk
that has passed more than a small, fixed number of dummies moves the start forward to the last dummy before the
first element it found, after walking that stretch once more to make sure no insertion came in before it meanwhile;
an insertion during that check voids it, and while one walk moves the start the others leave it. Only their walk
moves the start forward: an erasure leaves it where it is. [clear](clear.md) walks from the head, not from the
start: it takes out the dead dummies before the start, which the walks of `begin` and `empty` never pass.

So a call costs the dummies and erased nodes between the start and the first element: the dummies of the buckets in
use there, and the dead ones not yet taken out, which the call takes out, once. The first call after a chain of
erasures pays the dead dummies the chain left there: about a millisecond after 100 000 erasures, 6 to 9 after a
million (measured), and the calls after it none of them. While nothing is inserted before the start, that is
constant amortized over the erasures: the dummies that erasures emptied are walked by the call that moves the start
past them, and the calls after it begin there; `while (!m.empty()) m.erase(m.begin())` is linear in the elements.
An insertion lowers the start to its bucket whatever becomes of its element, so a key inserted before the first
element and erased again, the churn of a map nearly empty after a peak, leaves the next call a walk over the dummies
from that bucket to the first element: at most the buckets in use, once the dead dummies there are out. A lowering
leaves at most four times the elements its erasure saw, and each of the 16 stripes of the count looks at least every
16 of its erasures (every `bucket_count() / 128` when the buckets in use are many), so the erasures after a stripe's
last look lower nothing until a later look: once the erasures stop, the buckets in use are at most about eight times
the elements, about a thousand while they are few, or the floor. A map emptied by [clear](clear.md) is at its floor:
at the default 16, a call walks at most those 16 dummies, under such churn too, whatever the peak was, and without
churn the first call moves the start past them and the calls after it walk none.

The price of the start: `empty` and `begin`, the `const` forms included, may write one word of the map, the start,
when they move it; they take out the dead dummies they pass, a marker allocated for each; and the first call after
the array doubled, or after the start bucket's dummy was taken out, may set the start bucket's slot, making the
bucket's dummy, as the first lookup in a bucket does: a write and at most one allocation, once. Calls that run at the
same moment may each walk the same stretch before one of them has moved the start. A full iteration passes every
dummy after the start, linear in the elements, the buckets in use and the dead dummies not yet taken out, which the
steps of an iterator that `begin` made take out, once each (an iterator begun before the array doubled takes out
none: the array it holds was replaced), so that the next iteration walks none of them; an
iterator that `find` or an insertion returned steps past them and leaves them. `size` reads the striped count and
walks nothing.

The count of the elements is striped over 16 cells, each on a cache line of its own, so that threads inserting and
erasing at once write different lines, and a seventeenth line holds the words the map writes rarely. The 17 lines of
[config::cache_line_size](../../core/config.md) (2176 bytes with lines of 128) are a managed object of the map's own, which only its
constructors set and nothing else holds. So a map keeps no plain memory: all it holds is managed and counted by the
collector's trigger, and a map inside a managed object that is let go of brings the next collection on by its whole
size. A map of one key, with the object that holds it, is about 2512 bytes of managed memory in 8 allocations: the
counters, and about 340 bytes in the smaller objects (the holder, the array of buckets, the dummies, the key's node),
measured in a Debug build, where managed memory is counted. Made and let go of 400 000 times, maps of one key peaked
at 37-43 MB of resident memory; with the counters in plain memory, which the trigger does not see, the same loop
peaked at 205-295 MB (Release, measured on 2026-11-06 under a load of about 36).

## Template parameters

| Parameter | Description |
|---|---|
| `Key` | The type of the keys: any object type that `Hash` hashes and `KeyEqual` compares. |
| `T` | The type of the mapped values: any object type the element is constructed with; `value_or` copies it. |
| `Hash` | A function object returning the `size_t` hash of a key. Its call must be noexcept: one that is not is rejected at compile time, but for the function objects of `std` (`std::hash`, `std::equal_to`, `std::less`, …), taken as they are. With `is_transparent` declared, as by `KeyEqual`, the lookups and `erase` take a key of another type. `std::hash` of an integer, an enumeration, a pointer or a `std::string` is not keyed: which keys share a bucket can be worked out outside the process, so keys a peer chooses (ids, numbers read from the network) take a keyed `Hash`, one over [hash::siphash](../../hash/siphash/README.md) with a key drawn once; a [string](../../core/string/README.md) key is keyed already. |
| `KeyEqual` | A function object comparing two keys for equality, consistent with `Hash`. Its call must be noexcept: one that is not is rejected at compile time, but for the function objects of `std` (`std::hash`, `std::equal_to`, `std::less`, …), taken as they are. |

## Member types

| Type | Definition |
|---|---|
| `key_type` | `Key` |
| `mapped_type` | `T` |
| `value_type` | `pair<const Key, T>` |
| `size_type` | `size_t` |
| `difference_type` | `ptrdiff_t` |
| `hasher` | `Hash` |
| `key_equal` | `KeyEqual` |
| `iterator` | a forward iterator over `value_type` that holds its node, `std::forward_iterator` |
| `const_iterator` | the same over `const value_type` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](map.md) | constructs the map |
| `(destructor)` | frees the counters; leaves the nodes, the elements in them and the bucket array to the collector |

#### Iterators

| Function | Description |
|---|---|
| [begin, cbegin](begin.md) | an iterator to the first element of the list |
| [end, cend](end.md) | an iterator past the last element |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether the map holds an element |
| [size](size.md) | the number of elements, the sum of the striped counts |

#### Modifiers

| Function | Description |
|---|---|
| [clear](clear.md) | erases every element there is |
| [insert](insert.md) | inserts an element, or the elements of a range, unless the key is taken |
| [emplace](emplace.md) | constructs an element in place unless the key is taken |
| [try_emplace](try_emplace.md) | inserts an element built from the key and arguments only when the key is absent |
| [erase](erase.md) | erases the element under a key, or at an iterator |

#### Lookup

| Function | Description |
|---|---|
| [count](count.md) | the number of elements under a key, 0 or 1 |
| [find](find.md) | an iterator to the element under a key |
| [contains](contains.md) | checks whether the map holds a key |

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

#### From concurrent::mixin::lookup

The read whose body is the same in both lock-free maps ([concurrent::mixin::lookup](../mixin/lookup/README.md)).

| Function | Description |
|---|---|
| [value_or](../mixin/lookup/value_or.md) | a copy of the value under a key, or a fallback |

## Complexity

- `find`, `contains`, `count`, `value_or`: constant on average, the walk from the bucket's dummy over the elements
  of the bucket, one on average at a load factor of one; linear in the size when every key falls into one bucket.
  After the buckets in use fell, plus the dead dummies between the bucket's dummy and the key not yet taken out,
  which a lookup that has passed a small, fixed number of them takes out after its answer.
- `insert`, `emplace`, `try_emplace`, `erase`: the same search, then one compare-exchange; an insertion also reads
  the start of the walks, and writes it only when it lies past the key's bucket or a walk is moving it; an insertion
  that doubles the array copies its slots, amortized constant; an erasure that lowers the buckets in use writes one
  word. The dummies of the buckets given up are taken out by the operations that pass them, each once, so a chain of
  erasures costs the list once more in all and no erasure walks it.
- `size`, `bucket_count`: constant. `empty`, `begin`: the dummies and erased nodes between the start and the first
  element; constant amortized over the erasures while nothing is inserted before the start, and after keys inserted
  before the first element and erased again, linear in the dummies from the lowest such key's bucket to the first
  element, at most the buckets in use; plus, once, the dead dummies there not yet taken out, those of the peak at
  most ([How it works](#how-it-works)). A full iteration: linear in the elements, the buckets in use and the dead
  dummies not yet taken out. `clear`: linear in the elements and the dummies, those of the peak not yet taken out
  included.

A node is allocated per element and one per bucket used, and a marker per element erased and per dummy taken out;
the array keeps the slots of the peak, 8 bytes each. At sixteen threads a lookup is 4.9 ns and a mixed operation 15,
against 62 and 144 for `std::unordered_map` under a mutex
([Benchmarks: Concurrent containers](../benchmarks.md#concurrent-containers)).

## Iterator invalidation

An iterator is never invalidated: it holds its node by a `tracked_ptr`, whatever the other threads insert or erase,
whether the array doubles or the buckets in use fall. An iterator to an erased element still reads the element as it was, and
its increment goes on to the elements after it in the list. Iteration is weakly consistent, as Java's: it skips the
elements erased since it passed them and may or may not see the ones inserted meanwhile.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Count {
    atomic<int> n = 0;
};

int main() {
    concurrent::map<string, tracked_ptr<Count>> counts;
    vector<thread> threads;
    for (int t : range(8)) {
        threads.emplace_back([&counts, t] {
            for (int i : range(10000)) {
                string word = "w" + to_string((i * 8 + t) % 1000);
                // one Count per word, whichever thread gets there first
                auto [it, fresh] = counts.try_emplace(word, make_tracked<Count>());
                ++it->second->n;
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    int total = 0;
    for (auto& [word, count] : counts) {
        total += count->n;
    }
    println("{} words, {} occurrences, {} buckets", counts.size(), total, counts.bucket_count());
}
```

Output:

```text
1000 words, 80000 occurrences, 1024 buckets
```

## See also

- [set](../set/README.md): the same table with the key as the element
- [sorted_map](../sorted_map/README.md): the map in key order, a skip list, and the marker nodes both share
- [cache](../cache/README.md), [weak_map](../weak_map/README.md), [intern](../intern/README.md): the structures over
  this table
- [map](../../core/map/README.md): the sequential map with the full `std::unordered_map` interface
- [README: Lock-free containers](../README.md#lock-free-containers), [README: The rules](../README.md#the-rules)
- [concurrent::family::associative](../family/associative.md): the family of the lock-free maps and sets
- [concurrent::family::lookup](../family/lookup.md), [concurrent::mixin::lookup](../mixin/lookup/README.md): the
  family of the lock-free maps read by their key, and its provider
