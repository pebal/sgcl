[sgcl](../../README.md) › [concurrent](../README.md)

# sgcl::concurrent::weak_set\<Key\>

```cpp
#include <sgcl/concurrent/weak_set.h>   // or <sgcl/concurrent.h>

namespace sgcl::concurrent {
    template<class Key>
    class weak_set {
    public:
        using families = sgcl::families<sgcl::family::weak_container<Key>>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::concurrent::weak_set<Key>` is the [weak_set](../../core/weak_set/README.md) shared by any number of threads without a
lock: a set of objects that does not keep them alive, the [concurrent::weak_map](../weak_map/README.md) of nothing but keys,
over the lock-free hash table of [concurrent::set](../set/README.md), the split-ordered list of Shalev and Shavit. An object
is inserted, found and erased by a `tracked_ptr<Key>` to it and held by a [weak_ptr](../../core/weak_ptr/README.md); an entry
whose object the collector has found unreachable is dead: never found, passed over by the iteration, dropped by a
sweep. Objects registered from several threads without being owned there: the open connections, the listeners, the
instances of a class, a set that forgets.

Hashing, equality and the sweeps are those of `concurrent::weak_map`: the entries are hashed and compared by the
object's address, which the weak pointer's cell keeps with the expiry bit once the object is gone, so a dead entry
equals no strong pointer and no live key; the key is the weak pointer alone, its hash unchanged when the object dies,
and an entry is erased by its place in the list without hashing it again; and the insertion that brings the count
since the last sweep to as many as the set had entries after it, or half its buckets in use when that is more (16 at
least), sweeps the dead entries out, one sweep at a time and no thread waiting for it; the erasures of a sweep lower
the buckets in use as the entries fall below a quarter of them, and the sweep takes out the dead dummies it passes,
so after many objects died at once the buckets in use and the dummies follow the entries down, the array keeping the
slots of its peak.

What differs from `std::unordered_set`: the element is the object, compared by identity, not by value, and held only
while an iterator stands on it. What differs from the sequential `weak_set`: there is no `const_iterator`, and the
set is neither copied nor moved. What differs from Java, which has no weak set of its own and makes one with
`Collections.newSetFromMap(new WeakHashMap<>())` under `Collections.synchronizedSet`: the set is shared without a
lock, and compares by identity, not by `equals`. Go's library has no weak set.

## Rules

- Every member function may be called from any thread at any time, and none waits. `find`, `contains` and `count` are
  lock-free, not wait-free, as the lookups of [map](../map/README.md) are (a word they follow is read again while
  another thread changes that very word), and write nothing of the table but the dummy of the object's bucket when it
  has none, which the first lookup or insertion in the bucket makes (an allocation and a compare-exchange, lock-free,
  once per bucket while it is in use); a lookup that has passed a small, fixed number of dead dummies of buckets no
  longer in use takes them out after its answer. `insert` and `erase` are lock-free and linearizable at the table's
  compare-exchange: of two threads inserting the same object, exactly one gets `true`. `sweep` and `clear` are walks
  of lock-free erasures.
- Iteration is weakly consistent: an iterator holds its node and, on a live entry, the object as a strong pointer,
  so it is valid whatever the other threads do and the object cannot die under it; it skips the entries erased since
  it passed them and may or may not see the ones inserted meanwhile. An iterator is a tracked object then, and lives
  where the set may.
- An entry is dead once a cycle has found its object unreachable and settled; between the object becoming unreachable
  and that cycle, it is found and visited like any other: the lag of any garbage collector. A lookup with a strong
  pointer always finds that object's entry. An iteration may pass over an entry whose key a cycle found unreachable
  and has not settled, and the cleanup leaves such an entry in place; if the object is taken back, the entry is there
  again ([weak_ptr](../../core/weak_ptr/README.md)).
- `size()` counts the dead entries not yet swept, and under concurrent modification is a snapshot of no particular
  moment ([README: The rules](../README.md#the-rules), 5); `size()` and `empty()` are exact after a `sweep()` with the
  threads quiet.
- Non-copyable, non-movable: a shared structure has one place.

## How it works

The table is the split-ordered list of [concurrent::set](../set/README.md#how-it-works), with its buckets in use, its
dummies and the start of its walk, and its count is that list's: 17 cache lines, 16 cells on lines of their own and a
line of the table's rarely written words (2176 bytes with lines of 128), a managed object of the weak set's own that
only its constructors set. A weak set keeps no plain memory, and all it holds is counted by the collector's trigger.

An entry is a node of the list, its link, its place and its kind (24 bytes) followed by the key's weak pointer (8
bytes), and the key's weak cell, a managed object of 8 bytes made at the insertion. With the table's share, the
dummies and slots of one to two buckets in use an entry, an entry takes about 80 bytes of managed memory (measured at
1000 and 4000 entries, the objects apart). An erasure through an iterator, a sweep's or `clear`'s included, unlinks
a node from the place its hash chose at the insertion and computes no hash; a lookup or an erasure by an object hashes
its address.

## Template parameters

| Parameter | Description |
|---|---|
| `Key` | The type of the objects: any type a `tracked_ptr` points to, a class, an abstract base, `int`. It is neither hashed nor compared: the element is the object's identity. |

## Member types

| Type | Definition |
|---|---|
| `key_type` | `Key` |
| `key_pointer` | `tracked_ptr<Key>` |
| `weak_type` | `weak_ptr<Key>` |
| `size_type` | `size_t` |
| `reference` | `key_pointer`: what an iterator gives out, the object, held |
| `iterator` | a forward iterator over the live objects, of a class of the library; `*it` is a `key_pointer`, `(*it)->member` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](weak_set.md) | constructs an empty set |
| `(destructor)` | leaves the nodes to the collector |

#### Iterators

| Function | Description |
|---|---|
| [begin](begin.md) | an iterator to the first live object |
| [end](end.md) | an iterator past the last entry |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether the set holds an entry, a dead one included |
| [size](size.md) | the number of entries, the dead ones not yet swept included |

#### Modifiers

| Function | Description |
|---|---|
| [clear](clear.md) | erases every entry |
| [insert](insert.md) | inserts an object, unless the set holds it |
| [erase](erase.md) | erases an object, or the entry an iterator stands on |
| [sweep](sweep.md) | erases the entries whose objects are gone |

#### Lookup

| Function | Description |
|---|---|
| [count](count.md) | the number of entries of an object, 0 or 1 |
| [find](find.md) | the entry of an object |

#### From mixin::weak_container

The question whose answer is the same in every weak container ([mixin::weak_container](../../core/mixin/weak_container/README.md)).

| Function | Description |
|---|---|
| [contains](../../core/mixin/weak_container/contains.md) | checks whether the set holds an object |

## Complexity

- `find`, `contains`, `count`, `erase`: constant on average, a walk of the object's bucket, which holds an entry or
  two: the buckets in use double once the entries outnumber them. The dead dummies the walk passes are taken out,
  each once over all the operations; an erasure that lowers the buckets in use writes one word.
- `insert`: constant on average, plus, every so many insertions, a sweep linear in the number of entries and the
  dummies it passes: amortized constant, as the sweep comes after as many insertions as the set had entries, or half its
  buckets in use when that is more, also after a mass death.
- `sweep`, `clear`: linear in the number of entries and the dummies they pass, the dead ones not yet taken out
  included, which they take out. `size`: constant.
- `empty`, `begin`: the dummy nodes between the table's start and its first entry, as in
  [set](../set/README.md#how-it-works): constant amortized over the erasures and sweeps while nothing is inserted
  before the start, and after objects inserted before the first entry and erased or swept again, linear in the
  dummies between the lowest bucket inserted into since the last call and the first entry, at most the buckets in
  use, which the erasures and sweeps lower with the entries; plus, once, the dead dummies there not yet taken out;
  for `begin`, plus the dead entries before the first live one and the dummy nodes among them, which it passes
  without dropping the entries. A full iteration: linear in the entries, the buckets in use and the dead dummies not
  yet taken out. `end`: constant.

## Iterator invalidation

An iterator is never invalidated: it holds its node, and on a live entry its object, as tracked pointers. An entry
erased while an iterator stands on it stays readable through it, and the iterator walks on from it to the entries
after.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Connection {
    int id;
    atomic<int> notices = 0;
};

int main() {
    concurrent::weak_set<Connection> open;  // every open connection, owned elsewhere
    concurrent::queue<tracked_ptr<Connection>> kept;  // the connections that stay open
    vector<thread> acceptors;
    for (int t : range(4)) {
        acceptors.emplace_back([&open, &kept, t] {
            for (int i : range(100)) {
                tracked_ptr c = make_tracked<Connection>(t * 100 + i);
                open.insert(c);
                if (i % 50 == 0) {
                    kept.push(c);  // the rest are closed when their thread drops them
                }
            }
        });
    }
    for (auto& a : acceptors) {
        a.join();
    }

    collector::force_collect(true);  // optional, for the demonstration: the closed ones die
    int reached = 0;
    for (tracked_ptr c : open) {  // the open connections alone, each held
        ++c->notices;
        ++reached;
    }
    println("{} connections reached", reached);

    open.sweep();
    println("{} entries after a sweep", open.size());
}
```

Output:

```text
8 connections reached
8 entries after a sweep
```

## See also

- [concurrent::weak_map](../weak_map/README.md): a value for each object
- [weak_set](../../core/weak_set/README.md): the sequential set
- [weak_ptr](../../core/weak_ptr/README.md): what holds the object
- [concurrent::set](../set/README.md): the hash table underneath, and its rules
- [README: Weak containers](../README.md#weak-containers), [README: Lock-free
  containers](../README.md#lock-free-containers), [core: Weak containers](../../core/README.md#weak-containers)
- [mixin::weak_container](../../core/mixin/weak_container/README.md), [family::weak_container](../../core/family/weak_container.md): the family of the weak containers
