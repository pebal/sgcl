[sgcl](../../README.md) › [core](../README.md)

# sgcl::weak_map\<Key, T\>

```cpp
#include <sgcl/core/weak_map.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class Key, class T>
    class weak_map {
    public:
        using families = sgcl::families<family::weak_container<Key>>;
    };
}
```

**Requires [box](../box/README.md) outside a stack or a managed object.**

`sgcl::weak_map<Key, T>` maps objects to values without keeping the objects alive. The key is the object itself,
its identity and not its contents: an entry is looked up, made and erased by a `tracked_ptr<Key>` to the object,
and held by a [weak_ptr](../weak_ptr/README.md). An entry whose object the collector has found unreachable is dead: never
found, passed over by the iteration, erased by the calls that change the map next. Metadata attached to objects from outside, a cache keyed by
the object, a registry that forgets. [weak_multimap](../weak_multimap/README.md) holds several values per object,
[weak_set](../weak_set/README.md) the objects alone, and [concurrent::weak_map](../../concurrent/weak_map/README.md) is the map shared by
threads without a lock.

The entries are hashed and compared by the object's address, which the weak pointer's cell holds while the object
lives, and once it is gone with the expiry bit the collector sets before the address can be handed out again (the
weak phase runs before the sweep that frees the slot: [weak_ptr](../weak_ptr/README.md)). So a dead entry equals no strong
pointer and no live key: it can neither be found by an object nor block the entry of the object that takes the slot
next; it equals an expired weak pointer of its object, by which [erase](erase.md) drops it at once (the key an
[expiry_queue](../expiry_queue/README.md) hands out). The map watches each object it holds in an expiry queue of its
own, so the cycle that sweeps an object hands the map its key; every call that changes the map (an insertion, an
erasure), after its own work, erases the entries of at most 8 such keys, and [sweep](sweep.md) of all of them at
once. A dead entry
is erased by the work of the calls that follow its cycle, never by a pass over the map; [size](size.md) counts the
dead entries not yet erased.

The values are the map's own, destroyed with the entry. A value holding a strong pointer to its own key keeps the
key alive, and the entry with it: the map has no ephemerons. A `sorted_multimap<const Node*, …>` would not do: a raw
address in a managed container is a word holding a heap address, which the pointer map built by elimination
([Pointer maps](../../../garbage_collector/overview.md#pointer-maps)) follows like a `tracked_ptr`, so the map would
keep every object alive by its key.

What differs from `std::unordered_map`: the key is the object, compared by identity and given apart from the value
(`emplace(object, a...)`, not a pair); `emplace` searches first and builds nothing when the object has an entry, as
`try_emplace` does; the iteration hands out the object, held, with a reference to its value; there is no `at`, and
the map is moved but not copied. What differs from Java's `WeakHashMap`: the key is compared by identity, not by
`equals`, as in Java's `IdentityHashMap`. Go's library has no weak map.

## Rules

- The values may be, or hold, tracked pointers: the nodes are managed objects. A value that reaches its own key
  keeps the key, and so the entry, alive for as long as the entry is in the map.
- An entry is dead once a cycle has found its object unreachable and settled; between the object becoming unreachable
  and that cycle, it is found and visited like any other: the lag of any garbage collector. A lookup with a strong
  pointer always finds that object's entry. An iteration may pass over an entry whose key a cycle found unreachable
  and has not settled, and the cleanup leaves such an entry in place; if the object is taken back, the entry is there
  again ([weak_ptr](../weak_ptr/README.md)).
- The iteration hands out the object as a strong pointer, held while the iterator stands on the entry: the entry cannot
  die under it. An iterator is a tracked object then.
- The value of an entry is stable while the entry is in the map; a reference to it is invalid once the entry is
  erased, by the program or with its object's key, as in `std::unordered_map`.
- Thread safety is that of `std::unordered_map`: concurrent readers, or one writer, with the program's own
  synchronization ([The rules](../README.md#the-rules), 6). The collector expiring a key's cell at the same time is
  safe.
- Movable, not copyable. A moved-from map is empty and works as a new one. A map that is gone, cleared or assigned to
  calls nothing: the nodes that watched its objects are freed by the cycle that frees the queue they watched for
  ([expiry_queue](../expiry_queue/README.md)).

## How it works

An entry is a node of the table underneath ([map](../map/README.md)), with the object's weak pointer and the value,
and a node of the map's expiry queue, 16 bytes, made when the object gets its entry: an entry with a `long` value
took 65 bytes of managed memory, 49 of them the table's (`benchmarks/core/weak_map.cpp`, the case `bytes`, a million
entries). The queue's node watches the object for as long as the object lives, read by the collector once a cycle,
young cycles too ([expiry_queue](../expiry_queue/README.md)): beside a map of a million live entries, a full
collection took about 4 ms more than without the queue, about 4 ns an entry, all of it in the sweep phase (the walk
of the nodes and the sweep of their own pages; the marking takes the same time), on the collector's thread alone as
with two helper threads (20.6 against 16.4 ms), whose passes the walk does not share; a young one took 4.5 against
2.4 ms (the cases `cycle` and `cycle_queue`). The cycle that sweeps the object turns the node into
the object's expired key, queued for the map. Every call that changes the map, after its own work, takes at most 8 keys and erases
the entries equal to each, one lookup in the table a key, the buckets of all of them asked for before the first
erase so that their misses overlap, the values destroyed on the calling thread; a call that
finds no key costs one read of a word. So no call's work depends on how many objects one cycle swept: after a cycle
that swept a million of a map's objects, each of the next 125 000 changing calls erased 8 entries, in about a
microsecond. [sweep](sweep.md) takes every key there is, by a lookup each while they are few; once they pass a
quarter of the map's entries, it erases the rest of the dead entries in one walk of the table in order, which costs
less an entry than a lookup, the keys left taken before it without a lookup and only those handed in while it
walks looked up after it. A lookup, [size](size.md), [empty](empty.md) and the
iteration erase nothing, the iteration passing over the dead entries.

An entry erased while its object lives leaves the node watching (a queue does not withdraw an observation) and keeps
the object's weak pointer: the last one so erased in a word of the map's own, the ones before it in a set of the
map's own, one insertion into it each: when the object gets an entry again, the word or the set gives the weak
pointer back and no second node is made, so a loop that erases and inserts the same live objects
holds one node an object, however long it runs; one that erases an object and inserts it again at once touches only
the word. The node and the kept weak pointer go when the object dies and its key
comes: an object erased alive and not inserted again costs the map 65 to 72 bytes while it lives (its node, 16, the
kept weak pointer's cell, 8, its node in the set, 32, and its share of the two tables' buckets), and after its death,
once its key has come, 18 to 28: the buckets' share alone, which a table keeps at its peak (measured with 16 384 and
65 536 such objects, the test `TheKeysOfObjectsErasedAliveLeaveWithTheObjects`). The map holds a node for every object that has an entry or was erased alive and still lives: its memory is
bounded by those objects, not by the insertions. A program that erases its keys as often as it inserts them, and
holds them anyway, pays that set for nothing: a [map](../map/README.md) keyed by `tracked_ptr` is cheaper.

## Template parameters

| Parameter | Description |
|---|---|
| `Key` | The type of the objects: any type a `tracked_ptr` points to, a class, an abstract base, `int`. It is neither hashed nor compared: the key is the object's identity. |
| `T` | The type of the values: any object type constructible from the arguments of the insertion; it need not be copyable or movable, as `emplace` and `operator[]` construct it in the entry. It may be, or hold, tracked pointers. |

## Member types

| Type | Definition |
|---|---|
| `key_type` | `Key` |
| `key_pointer` | `tracked_ptr<Key>` |
| `mapped_type` | `T` |
| `weak_type` | `weak_ptr<Key>` |
| `size_type` | `size_t` |
| `reference` | a struct of the library with the members `key_pointer key` and `T& value`: what an iterator gives out, the object, held, and its value |
| `const_reference` | the same with `const T& value`: what a `const_iterator` gives out |
| `iterator` | a forward iterator over the live entries, of a class of the library; `*it` is a `reference`, `it->key`, `it->value` |
| `const_iterator` | the same over `const_reference`; an `iterator` converts to it |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](weak_map.md) | constructs an empty map, or takes one over |
| `(destructor)` | destroys the values; the nodes are left to the collector |
| [operator=](operator_assign.md) | takes the entries of another map over |

#### Element access

| Function | Description |
|---|---|
| [operator[]](operator_at.md) | the value of an object, made when the object has none |

#### Iterators

| Function | Description |
|---|---|
| [begin, cbegin](begin.md) | an iterator to the first live entry |
| [end, cend](end.md) | an iterator past the last entry |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether the map holds an entry, a dead one included |
| [size](size.md) | the number of entries, the dead ones not yet erased included |

#### Modifiers

| Function | Description |
|---|---|
| [clear](clear.md) | erases every entry |
| [insert](insert.md) | inserts a value for an object, unless the object has one |
| [insert_or_assign](insert_or_assign.md) | inserts a value for an object, or assigns it to the one there |
| [emplace](emplace.md) | constructs a value for an object in place, unless the object has one |
| [erase](erase.md) | erases the entry of an object, by a strong or a weak pointer, or the one an iterator stands on |
| [sweep](sweep.md) | erases the entries whose objects are gone |

#### Lookup

| Function | Description |
|---|---|
| [count](count.md) | the number of entries of an object, 0 or 1 |
| [find](find.md) | the entry of an object |

#### From mixin::weak_container

The question whose answer is the same in every weak container ([mixin::weak_container](../mixin/weak_container/README.md)).

| Function | Description |
|---|---|
| [contains](../mixin/weak_container/contains.md) | checks whether an object has an entry |

## Complexity

- `find`, `contains`, `count`: constant on average.
- `insert`, `emplace`, `insert_or_assign`, `operator[]`, `erase`: constant on average, the erasure of the entries of
  at most 8 dead objects included.
- `sweep`: linear in the number of dead objects whose keys have come, constant on average a key, plus one walk of
  the table once they pass a quarter of its entries. `clear`: linear in
  the number of entries. `size`, `empty`, `end`: constant. `begin`: constant, plus the dead entries before the first
  live one, which it passes.

## Iterator invalidation

| Operations | Invalidated |
|---|---|
| all read-only operations, `insert`, `emplace`, `insert_or_assign`, `operator[]`, `sweep` | never: an iterator stands on a live entry and holds its object, so no erasure of the dead entries drops its entry, and a growth of the table keeps every node where it is |
| `erase` | the iterators to the erased entry |
| `clear`, `operator=` | always |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Node {
    int id;
};

void name_a_temporary(weak_map<Node, string>& names) {
    tracked_ptr node = make_tracked<Node>(2);
    names[node] = "temporary";
}

int main() {
    // A name for any node, without owning one: the entry dies with its node
    weak_map<Node, string> names;
    tracked_ptr root = make_tracked<Node>(1);
    names[root] = "root";
    name_a_temporary(names);
    println("{} entries", names.size());

    collector::clear_stack();  // the dead frame zeroed: nothing on the stack keeps the node
    collector::force_collect(true);  // optional, for the demonstration
    for (auto [node, name] : names) {
        println("{}: {}", node->id, name);
    }
    size_t swept = names.sweep();
    println("{} swept, {} left", swept, names.size());
}
```

Output:

```text
2 entries
1: root
1 swept, 1 left
```

## See also

- [weak_multimap](../weak_multimap/README.md): several values per object
- [weak_set](../weak_set/README.md): the objects alone; [weak_ptr](../weak_ptr/README.md): the key
- [expiry_queue](../expiry_queue/README.md): the expired weak pointers of the objects it watches, handed out on the program's thread, for the cleanup
  that needs the object
- [map](../map/README.md): the table underneath
- [concurrent::weak_map](../../concurrent/weak_map/README.md): the map shared by threads without a lock
- README: [Weak containers](../README.md#weak-containers) under [Weak pointers](../weak_ptr/README.md),
  [The rules](../README.md#the-rules)
- `tests/containers/weak_map.cpp`: every behaviour above, checked.
- [family::weak_container](../family/weak_container.md), [mixin::weak_container](../mixin/weak_container/README.md): the family of the weak containers and its provider
