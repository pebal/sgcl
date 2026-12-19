[sgcl](../../README.md) › [concurrent](../README.md)

# sgcl::concurrent::intern\<T, Hash, KeyEqual\>

```cpp
#include <sgcl/concurrent/intern.h>   // or <sgcl/concurrent.h>

namespace sgcl::concurrent {
    template<class T, class Hash = std::hash<T>, class KeyEqual = std::equal_to<T>>
    class intern;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::concurrent::intern<T, Hash, KeyEqual>` is a pool where equal values share one managed object, shared by any
number of threads: Go's `unique` package, Java's `String.intern`. [of](of.md) is the canonical object of a
value, the one the pool holds when it is alive, or a new one made from the value and entered; so a program holds
one copy of each distinct value it interns and compares two by their identity, a pointer comparison, where a
comparison of the contents would cost a walk. The values of a field that repeats across many records (a host, a
tag, a symbol, a type name), the keys of a large map, the atoms of an interpreter.

The pool does not keep its objects alive: it holds each one by a [weak_ptr](../../core/weak_ptr/README.md). An
object nobody holds any more is collected, and its entry is dead from then on: never found, since it equals
nothing, and never in the way of the entry that replaces it, which the next `of` of that value adds beside it.

A pool of `sgcl::string` (of any [basic_string](../../core/string/README.md)) keeps the string itself. A string is one word
pointing at an object never modified, compared by identity first, so the pool of strings keeps its entries on the
strings' own objects rather than on objects holding strings: an entry is a weak pointer made from the string's own
word, with no copy of the string and no raw address, so a string of any length enters. `of` hands back a `string`,
not a pointer to one, the string made from a view when its value is new; a `string` passed in enters the pool as it
is when its value is new (Java's `String.intern`: the string itself, not a copy); the empty string, which is null, is
one value with no object, never entered and never looked up. [intern_string](../intern_string.md) is `make` on the
default pool of strings under a name that reads.

What differs from Go's `unique.Make`: the handle is the object itself, a `tracked_ptr` or the string, not a
`Handle` to ask for the value, and a program may have pools of its own besides the default one of each type,
`pool()`, which can be swept and cleared; and one object for one value is a weaker promise than Go's: an object a
cycle found unreachable and a weak pointer of the program's brought back lives on beside the new object its value
makes ([Rules](#rules)). What differs from Java's `String.intern`: any type interns, not only
strings.

## Rules

- The default pool of a type, [pool](pool.md), is a managed object under a [root_ptr](../../core/root_ptr/README.md),
  made on first use: what a global may hold.
- Every member function may be called from any thread at any time. `find` is lock-free, not wait-free (a link it
  follows is read again while another thread changes that very link), and writes nothing of the pool but the dummy of
  the value's bucket when it has none (the first lookup in a bucket makes it, as in [set](../set/README.md)); `of`
  and `make` are lock-free: an `of` that finds no live object makes one and enters its entry with the table's
  compare-exchange, and, when another thread's entry for the same value got in first, hands back that thread's object
  and lets its own die. So two threads interning the same new value at once both get one object, and no lock is taken
  anywhere. Nothing waits: a sweep runs one at a time, and a thread that finds one under way goes on.
- The handle is a `tracked_ptr<const T>` (the string itself for a pool of strings): the object is immutable, shared
  by everyone who interned the value, and alive for as long as anyone holds it. Its identity is the value's: two
  handles compare equal exactly when the values were equal at the time both were made and neither object was found
  unreachable by a cycle between (a value made again after that is a new object). An object a cycle found
  unreachable may still be brought back in that cycle, by a `lock()` of the program's own
  [weak_ptr](../../core/weak_ptr/README.md) to it or to an object that holds it, after the pool let it go: it lives
  on, and the next `of` of its value makes a new object beside it. An object taken through the pool itself, by `of`,
  `find` or `make`, keeps its entry.
- An entry is dead once a cycle has found its object unreachable; between the object becoming unreachable and that
  cycle, `of` still hands the object out, alive again: the lag of any garbage collector, and no harm.
- `T` is copied into its object by `of` (`T(value)` for a `value` of type `T`, or of any type `T` is constructible
  from); `Hash` and `KeyEqual` are default-constructed, and see the contents through the handle: an equality
  called with a `const T&` and a `const K&` for a lookup by a `K`.
- Non-copyable, non-movable: a shared structure has one place.

## How it works

An entry is a weak pointer to the canonical object and the hash it was placed with, an element of the lock-free hash
set of [concurrent::set](../set/README.md): a split-ordered list, its array of buckets pointing into the list at
dummy nodes. The hash is of the object's contents, which are gone with the object, and has its top bit set, so that
the word is never taken for a heap address by a conservative scan. A sweep or `clear` erases an entry by its place in
the list, which keeps the hash's bits, and computes no hash.

A lookup, by [of](of.md), [find](find.md) or [make](make.md), computes the value's hash once and walks once, from the
dummy node of the hash's bucket over the entries of that hash: each entry met is locked once, into the handle the
call hands back, and the object it locked to is compared with the value. The first live object equal to the value
is the answer, handed back with no second lock and no copy; an entry whose object has died locks to nothing and is
passed over. A value the pool knows costs its hash, the walk and a comparison of the contents for each live entry of
that hash, with nothing waited for and nothing allocated, but for the bucket's dummy node when the bucket has none
yet (its first use after the array of buckets grew, as in [set](../set/find.md)); for a string, the hash and the
comparison of its characters, linear in its length.

A value with no live object is made into one by `of`, and its entry entered: the insertion searches the bucket
again and, finding the value absent, makes the object (none for a `string` passed in, which enters as it is), the
weak cell of its entry and the entry's node, and links the entry with the table's compare-exchange; the hash the
lookup computed is the one the entry keeps. When another thread's entry for the value got in first, found by the
insertion's search or by winning the compare-exchange, that thread's object is handed back, and an object made
here, if any, is left to the collector; when that entry's object has died before it could be locked, the next try
enters a new entry. A new value costs the lookup's walk, the insertion's search and three allocations (the object,
its weak cell and the node), plus a weak cell and a node for each such retry.

The dead entries are swept out by an inserting thread every so many insertions, as the
[weak containers](../README.md#weak-containers) do it, and on [sweep](sweep.md). The table's buckets in use double
with the entries, as those of [concurrent::set](../set/README.md#how-it-works) do, but, unlike those of
[weak_set](../weak_set/README.md), the erasures of a sweep never lower them: they stay at their peak, so that every
slot of the table's array is written once and a lookup reads its bucket's slot without the hazard pointer of an
atomic load. After most of the pool's objects died, the pool keeps the dummy nodes of its peak's buckets and the
array of the peak, 8 bytes a slot, for as long as it lives; a program that needs that memory back interns into a
pool of its own and, when it has to, replaces it by a new one holding what it keeps, while the default
[pool](pool.md) keeps its peak for the program's life. A sweep walks the dummy nodes of the buckets as well as the
entries, so its threshold is the number of entries the pool kept, or half its buckets in use when that is more, and
a pool most of whose objects died at once is still swept at a cost its insertions pay: one sweep in as many
insertions as half the buckets of its peak. [empty](empty.md), [clear](clear.md) and a sweep walk the table's list
from the start it keeps before its first entry, as [concurrent::set](../set/README.md#how-it-works) does: the dummies of the buckets that sweeps emptied are walked by
the call that moves the start past them, not by every call after, while no value is entered before the start; a
value entered before the first entry and swept again leaves the next call a walk over the dummies from its bucket to
the first entry, at most the buckets of the array, paid again after each such value. A value nobody holds between
two calls may be collected in between, and the next `of` makes it again then: the pool pays where the program keeps
what it interned, and a value meant to stay between uses is kept by holding its handle.

The table's count is that of [concurrent::map](../map/README.md#how-it-works): 17 cache lines, 16 cells on lines of
their own and a line of the table's rarely written words (2176 bytes with lines of 128), a managed object of the
pool's own that only its constructor sets. A pool keeps no plain memory, and all it holds is counted by the
collector's trigger.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type of the values: an object type `make_tracked` makes, constructible from the values interned. A `basic_string` keeps the string itself (see above). |
| `Hash` | The hash of the values, `std::hash<T>` by default. With `is_transparent` in both `Hash` and `KeyEqual` (as `std::hash` and `std::equal_to` of a `string` have it), `of`, `find` and `make` take a value of another type and build no `T` for the search. Its call must be noexcept: one that is not is rejected at compile time, but for the function objects of `std` (`std::hash`, `std::equal_to`, `std::less`, …), taken as they are. `std::hash` of an integer, an enumeration, a pointer or a `std::string` is not keyed: which values share a bucket can be worked out outside the process, so values a peer chooses (ids, numbers read from the network) take a keyed `Hash`, one over [hash::siphash](../../hash/siphash/README.md) with a key drawn once; a [string](../../core/string/README.md) is keyed already. |
| `KeyEqual` | The equality of the values, `std::equal_to<T>` by default. Its call must be noexcept: one that is not is rejected at compile time, but for the function objects of `std` (`std::hash`, `std::equal_to`, `std::less`, …), taken as they are. |

## Member types

| Type | Definition |
|---|---|
| `value_type` | `T` |
| `handle` | `tracked_ptr<const T>`; `T` itself when `T` is a `basic_string` (`string`, `u16string` and the others) |
| `hasher` | `Hash` |
| `key_equal` | `KeyEqual` |
| `size_type` | `size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](intern.md) | constructs an empty pool |
| `(destructor)` | leaves the table to the collector; the objects live on where they are held |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether the pool holds an entry |
| [size](size.md) | the number of entries, the dead ones not yet swept included |
| [reserve](reserve.md) | grows the table for a number of entries up front |

#### Modifiers

| Function | Description |
|---|---|
| [sweep](sweep.md) | drops the entries whose objects are gone |
| [clear](clear.md) | forgets every object |

#### Lookup

| Function | Description |
|---|---|
| [of](of.md) | the canonical object of a value, made and entered when there is none |
| [find](find.md) | the canonical object of a value when one is alive, or null |

#### The default pool

| Function | Description |
|---|---|
| [pool](pool.md) | the default pool of the type, one for the program |
| [make](make.md) | `of` on the default pool: Go's `unique.Make` |

## Complexity

- `of`, `make`: constant on average, a search of the hash set; a new value adds the object made and the insertion,
  which searches the bucket again, and one insertion in as many as the pool has entries, or half its buckets in use
  when that is more (16 at least), runs a sweep, linear in the entries and the buckets in use ([Benchmarks](../benchmarks.md#the-bounded-queue-the-priority-queue-intern-and-the-weak-map)
  against Go's `unique.Make` and Java's `String.intern`).
- `find`: constant on average.
- `size`: constant, the sum of the table's stripes. `empty`: the dummy nodes between the table's start and its first
  entry; constant amortized over the sweeps while no value is entered before the start, and after values entered
  before the first entry and swept again, linear in the dummies between the lowest bucket entered into since the
  last call and the first entry, at most the buckets of the array ([How it works](#how-it-works)).
- `sweep`, `clear`: linear in the number of entries and the buckets in use, which stay at their peak.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Record {
    string host;  // one of a few values, repeated in every record
    int bytes;
};

// Log records parsed by several threads: every record holds the one interned string of its
// host, and the records of a host share the object
int main() {
    concurrent::queue<tracked_ptr<Record>> records;
    vector<thread> parsers;
    for (int t : range(4)) {
        parsers.emplace_back([&records, t] {
            for (int i : range(1000)) {
                string line = (i + t) % 2 ? "alpha.example 512" : "beta.example 1024";
                string_slice host = line.as_slice(0, line.find(' '));
                // no string made once the host is known
                records.push(make_tracked<Record>(concurrent::intern_string(host), 512));
            }
        });
    }
    for (auto& p : parsers) {
        p.join();
    }

    string alpha = concurrent::intern_string("alpha.example");  // the object the parsers got
    int of_alpha = 0;
    while (auto r = records.try_pop()) {
        if ((*r)->host.object() == alpha.object()) {  // compared by identity: one word
            ++of_alpha;
        }
    }
    println("{} records of alpha.example", of_alpha);
    println("{} strings in the pool", concurrent::intern<string>::pool().size());
}
```

Output:

```text
2000 records of alpha.example
2 strings in the pool
```

## See also

- [intern_string](../intern_string.md): the interned string of some characters
- [concurrent::set](../set/README.md): the table underneath
- [concurrent::weak_map](../weak_map/README.md), [concurrent::weak_set](../weak_set/README.md): the containers keyed by the identity
  of objects held weakly, whose sweep the pool shares
- [string](../../core/string/README.md): one word, compared by identity first, hashed once; [weak_ptr](../../core/weak_ptr/README.md):
  the entry; [root_ptr](../../core/root_ptr/README.md): how the default pool is held
- [README: Weak containers](../README.md#weak-containers)
