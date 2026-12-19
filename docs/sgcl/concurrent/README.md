[sgcl](../README.md) › concurrent

# sgcl::concurrent

```cpp
#include <sgcl/concurrent.h>   // namespace sgcl::concurrent
```

Structures shared by any number of threads: the containers of the textbooks without a lock, under the names of
`std` and with the interfaces of `java.util.concurrent` (a queue, a stack, two bounded rings, a sorted map and set, a
hash map and set), a priority queue under a lock, a cache over the hash map, the weak containers and a pool of
interned values for many threads, a value read by every thread and replaced whole, and the sketches many threads add
to at once: a Bloom filter, HyperLogLog and a count-min sketch. The module depends on
[core](../core/README.md) (and the sketches on the XXH3 of [hash](../hash/README.md)'s own code, which stands on core
alone): the structures stand on its containers and on its [atomic](../core/atomic.md) over a
`tracked_ptr`, which is core's and not this module's; the versions of the [immutable](../immutable/README.md)
containers are published to other threads through `copy_on_write`.

The idea the module rests on is that a collector is the reclamation scheme these algorithms need. The
Michael–Scott queue, the Treiber stack, the skip list of Herlihy and Shavit and the split-ordered list of Shalev
and Shavit are each written as the paper has them; in C++ they come with hazard pointers, epochs or counted
pointers, a scheme that decides when a node another thread may still be reading can be freed, and that scheme is
where the difficulty and the bugs are. Here a node is never reused while a thread holds it, so a link is a
`tracked_ptr` in an `atomic`, a compare-exchange is a compare-exchange, there is no ABA, and a popped or unlinked
node is garbage the collector reclaims. A hazard pointer exists in the library, one per thread inside
`atomic::load` for the length of the load, and nothing in the containers or in a program using them knows of it.

The channel of Go and its `select`, the queue with the synchronization of both ends and coroutines waiting on it,
are a class of the [async](../async/README.md) module built on these structures: its buffer is a ring of its own,
cells with sequence numbers as in `bounded_queue`, and its lists of waiters are `concurrent::queue`s ([channel](../async/channel/README.md)). The
containers against `std` under a mutex, Go and Java, in numbers, are on [benchmarks](benchmarks.md).

## The rules

1. A structure of the module holds `tracked_ptr`s, so it lives where one may: on a thread's stack or inside a
   managed object, never in `new`/`malloc` memory, a `std` container or a global
   ([The rules](../core/README.md#the-rules), 1). What a whole program shares goes into one managed object held
   by a [root_ptr](../core/root_ptr/README.md), a global; the default pool of `intern` is one. The iterators of the maps
   and sets and the snapshots of a `copy_on_write` are tracked pointers and live where their structure may.
2. A structure is neither copyable nor movable: a structure shared by threads has one place, and the threads
   reach it by reference or through the managed object that holds it. The sketches are the exception: a
   [bloom_filter](bloom_filter/README.md), a [hyperloglog](hyperloglog/README.md) and a
   [count_min_sketch](count_min_sketch/README.md) are handles, one word that copies share, since a sketch is
   merged, written to bytes and read back, and returned; `clone()` copies its data.
3. Every member function may be called from any thread at any time, concurrently with any other, unless the
   class says otherwise: `spsc_queue` has one producer and one consumer. What is lock-free, wait-free or
   linearizable, and what waits, is said on each class page and in the Notes of each function.
4. A `tracked_ptr` may not address an element or a node ([The rules](../core/README.md#the-rules), 4). There is
   no `front()` or `top()` by reference: the element is what `try_pop` returns, a copy is what `try_top` gives.
5. `size()` under concurrent modification is a snapshot of no particular moment, as Java's is; it is exact once
   the other threads are quiet.
6. **Families by declaration.** The structures that offer the same operations with the same meaning — the queues
   shared by threads, the rings among them, the lock-free maps and sets, the maps among them read by their key, the
   sketches — say so in one line in their body, `using families = sgcl::families<concurrent::family::queue<T>>;`,
   naming a tag of `concurrent::family` with its contract ([the families of concurrent](family/README.md)), and a
   function that takes any of them asks for the family by [req::declares](../core/req/declares.md):
   `req::declares<concurrent::family::queue<>> auto&`, `const req::declares<concurrent::family::lookup<>> auto&`.
   Membership is nominal: a type with the same members and no line is refused in one line at the call, and a class
   of the program with the line and the contract passes as the library's do. Two families have a provider,
   [mixin::bounded_queue](mixin/bounded_queue/README.md) (`try_push`, `empty` and `full` of the rings) and
   [mixin::lookup](mixin/lookup/README.md) (`value_or` of the maps); the other three have none. Every family is
   static: a call through it is the class's own, and nothing is made at the call. The queue is two families by what
   `pop` means: the queues here (`queue`, `stack`, `priority_queue`, `bounded_queue`, `spsc_queue`) wait in `pop` for
   an element and return it, core's adapters remove it, return nothing and never wait
   ([family::container_adapter](../core/family/container_adapter.md)); the rings are a family within the queues. The
   maps and sets are none of core's ranges: their walk is weakly consistent. The weak containers declare core's
   [family::weak_container](../core/family/weak_container.md), with the sequential ones. `sgcl/concurrent.h` brings the
   tags (`sgcl/concurrent/family.h`) and both providers. They stand in `sgcl::concurrent::family` and
   `sgcl::concurrent::mixin`, beside core's `sgcl::family` and `sgcl::mixin`: a file that writes both
   `using namespace sgcl;` and `using namespace sgcl::concurrent;` finds a bare `family::` and `mixin::` ambiguous,
   and writes `concurrent::family::` and `concurrent::mixin::`. The module's [error](error/README.md) declares core's
   [family::error](../core/family/error.md), the family of the library's errors
   (`const req::declares<family::error> auto&`).

### Lock-free containers

- The queues and the stack move an element out of its node or cell on the thread that pops it, into the `optional`
  returned, and destroy it there, as `std::queue::pop` and `std::stack::pop` do. `push`, `emplace`, `try_push` and
  `try_pop` never wait; `pop`, and `push` of a bounded ring, wait for an element or for room: in the rings and the
  priority queue a spin of a few microseconds, then a wait in the kernel. The ring of `bounded_queue` is not
  lock-free for all that: a cell a producer has won and not yet published stops the consumers there, and a cell a
  consumer has won and not yet released stops the producers a lap later, for the element's construction, or its move
  and destruction, and a store, or as long as that thread is off its processor; its `try_pop` answers nothing and its
  `try_push` full meanwhile, although later pushes or pops have returned, and those two answers are not linearizable
  ([bounded_queue: How it works](bounded_queue/README.md#how-it-works)).
- The maps and sets (`sorted_map`, `sorted_set`, `map`, `set`) are the one place in the library where an element
  outlives its erasure: the thread that erases cannot know who is reading it, so an element is destroyed by the
  collector with its node, once nothing holds the node. Their lookups are lock-free, not wait-free: a read of a link
  is made again while another thread changes that very link. They write nothing of the sorted ones; in `map` and
  `set` they write nothing but the dummy node of a bucket without one, which the first lookup in such a bucket
  makes, and a lookup that has passed a small, fixed number of dead dummies takes them out after its answer. Beside
  that a lookup writes only the collector's words: the thread's own hazard pointer and the barrier of the pointers
  it copies. `empty` and `begin` of `map` and `set` may write one word, the start of their walk, when
  they move it, and may make the start bucket's dummy as a lookup does; a call costs the dummies between that start
  and the first element, at most those of the buckets in use and, once, the dead ones there. The buckets in use of
  `map` and `set` double as the elements outnumber them, the array with them, and fall, one word the erasure that
  notices writes, as the elements fall below a quarter of them, never below the floor the constructor or `reserve`
  set; the array never shrinks, keeping the slots of its peak, 8 bytes each. The dummies of the buckets given up leave
  the list as the insertions, erasures and traversals pass them, each once, so the memory of a peak returns to the
  collector without a walk inside any erasure ([map: How it works](map/README.md#how-it-works)). Their insertions and
  erasures are lock-free and linearizable.
  Iteration is weakly consistent, as Java's: an iterator holds its node, is valid whatever the other threads do,
  skips the elements erased since it passed them and may or may not see the ones inserted meanwhile. There is no
  `operator[]`, `at`, `insert_or_assign` or node handle.
- A failed compare-exchange on one contended word backs off before the retry, exponentially, as the stack of
  Herlihy and Shavit does: up to `config::backoff_max` pause instructions ([config](../core/config.md)) at the
  head of the stack, in the lock of `priority_queue` and in `copy_on_write::update`, up to 1024 on the positions of
  `bounded_queue`.
- `priority_queue` is the exception, not lock-free on purpose: a binary heap under a spin-then-park lock, which
  every lock-free priority queue it was measured against lost to.

### Weak containers

- `weak_map`, `weak_set` and `intern` hold their objects by [weak_ptr](../core/weak_ptr/README.md): an entry whose object
  a cycle has found unreachable is dead, never found and passed over by a walk. Between the object becoming
  unreachable and that cycle the entry is found like any other: the lag of any garbage collector.
- The dead entries are swept by an inserting thread, the one whose insertion brings the count since the last sweep
  to as many as the container has entries, or half its buckets in use when that is more (16 at least), one sweep at a time
  and none waiting, so that an insertion stays lock-free; `sweep()` runs one on demand. The erasures of a sweep
  lower the buckets in use of `weak_map` and `weak_set` as those of `map` and `set` do, and the sweep takes out the
  dead dummies it passes, so after a mass death the buckets follow the entries down; `intern` never lowers its
  buckets in use and keeps the dummies of its peak. The sweep is safe under the threads because the collector expires a weak cell before the object's slot can be
  handed out again: an entry seen dead is dead for good.
- The key of `weak_map` and `weak_set` is the weak pointer alone (an entry of `weak_map` is that key and the value),
  hashed by the address its cell keeps after the object is gone; an entry of `intern` carries the hash of the
  contents, which are gone with the object. An erasure
  by an entry's place, a sweep's included, hashes nothing: the list keeps the hash in the node's place.

## Functions

| Function | Header | Description |
|---|---|---|
| [intern_string](intern_string.md) | `intern.h` | the interned string of some characters, from the default pool of strings: a `string_view` or a literal, no string made when the value is known |

## Classes

| Class | Header | Description |
|---|---|---|
| [bloom_filter](bloom_filter/README.md) | `bloom_filter.h` | a Bloom filter: no false negatives, a chosen rate of false positives, the textbook shape; added to by any thread with an atomic OR |
| [cache\<Key, T, Hash, KeyEqual\>](cache/README.md) | `cache.h` | a cache over the hash map bounded by a capacity (or a weight) and a time to live, the least recently used evicted by sampling: `get`, `put` and `get_or_compute` lock-free without a weight function, `get_or_load` one load per key for tasks, with a refresh |
| [copy_on_write\<T\>](copy_on_write/README.md) | `copy_on_write.h` | a value read by many threads and replaced whole: one load for an immutable snapshot, a copy and a compare-exchange for a change |
| [count_min_sketch](count_min_sketch/README.md) | `count_min_sketch.h` | how often each key was added, never under the truth, in a fixed table of atomic counters |
| [counter](counter/README.md) | `counter.h` | a count many threads add to at once, Java's `LongAdder`: cells on lines of their own, summed by `value()` |
| [error](error/README.md) | `error.h` | why bytes are not a sketch: a sentence and the byte |
| [hyperloglog](hyperloglog/README.md) | `hyperloglog.h` | the distinct keys counted in 2^p byte registers raised by an atomic maximum, Ertl's estimator; merged by the maximum |
| [intern\<T, Hash, KeyEqual\>](intern/README.md) | `intern.h` | a pool where equal values share one managed object (Go's `unique`, Java's `String.intern`), held weakly and compared by identity |

## Containers

| Container | Header | Description |
|---|---|---|
| [bounded_queue\<T\>](bounded_queue/README.md) | `bounded_queue.h` | Vyukov's bounded MPMC queue: a ring of cells with sequence numbers, one compare-exchange per operation, no allocation per element; Go's buffered `chan` without the lock |
| [map\<Key, T, Hash, KeyEqual\>](map/README.md) | `map.h` | the split-ordered list of Shalev and Shavit: a lock-free hash map whose buckets in use double with the elements and fall with them, its array never shrinking, without moving a node |
| [priority_queue\<T, Compare\>](priority_queue/README.md) | `priority_queue.h` | a binary heap under a spin-then-park lock, Java's `PriorityBlockingQueue`: the least element first, equal ones in the order they came |
| [queue\<T\>](queue/README.md) | `queue.h` | the Michael–Scott queue in the form of Java's `ConcurrentLinkedQueue`: unbounded, FIFO, `push`, `try_pop`, a blocking `pop` |
| [set\<Key, Hash, KeyEqual\>](set/README.md) | `set.h` | the hash table of `map` with the key as the element |
| [sorted_map\<Key, T, Compare\>](sorted_map/README.md) | `sorted_map.h` | the lock-free skip list of Herlihy and Shavit, Java's `ConcurrentSkipListMap`: a map in key order |
| [sorted_set\<Key, Compare\>](sorted_set/README.md) | `sorted_set.h` | the skip list of `sorted_map` with the key as the element |
| [spsc_queue\<T\>](spsc_queue/README.md) | `spsc_queue.h` | a ring for one producer and one consumer: wait-free, no compare-exchange, the cell the one line the two share |
| [stack\<T\>](stack/README.md) | `stack.h` | the Treiber stack: one word, `push`, `try_pop`, a blocking `pop`, a backoff after a lost exchange |

## Weak containers

| Container | Header | Description |
|---|---|---|
| [weak_map\<Key, T\>](weak_map/README.md) | `weak_map.h` | the [weak_map](../core/weak_map/README.md) shared by any number of threads: values attached to objects it does not keep alive, over the lock-free hash table |
| [weak_set\<Key\>](weak_set/README.md) | `weak_set.h` | the same table with the objects alone: a set of objects it does not keep alive |

## Mixins

The providers of the families' shared code ([the mixins](mixin/README.md), `namespace sgcl::concurrent::mixin`).

| Mixin | Header | Description |
|---|---|---|
| [bounded_queue](mixin/bounded_queue/README.md) | `mixin/bounded_queue.h` | `try_push` of a copy or a moved value, `empty`, `full` of a ring — `bounded_queue`, `spsc_queue` |
| [lookup](mixin/lookup/README.md) | `mixin/lookup.h` | `value_or`, by the key type and by a key of another type — `map`, `sorted_map` |

## Families

What a class of the library declares in its `families` line and what a function asks of it
([the families of concurrent](family/README.md), `namespace sgcl::concurrent::family`); a test checks a member with
`req::declares<T, concurrent::family::x>`. The weak containers declare core's
[family::weak_container](../core/family/weak_container.md).

| Family | Header | Description |
|---|---|---|
| [associative](family/associative.md) | `family.h` | a lock-free map or set shared by any number of threads: `find`, `insert`, `erase`, a weakly consistent walk |
| [bounded_queue](family/bounded_queue.md) | `family.h` | a queue of a fixed number of cells, a ring: `try_emplace`, `try_push`, `capacity`, `full` |
| [lookup](family/lookup.md) | `family.h` | a lock-free map read by its key: `try_emplace`, `value_or` |
| [queue](family/queue.md) | `family.h` | a queue shared by threads, whose `pop` waits for an element and returns it: `push`, `pop`, `try_pop`, `empty`, `size` |
| [sketch](family/sketch.md) | `family.h` | a sketch of a stream of keys many threads add to at once: `add`, `merge`, `clear`, `clone`, `to_bytes`, `from_bytes` |

## See also

- [Benchmarks](benchmarks.md): the containers against `std` under a mutex, Go and Java
- [atomic](../core/atomic.md), [atomic_ref](../core/atomic_ref.md): the lock-free atomic `tracked_ptr` the
  structures stand on
- [channel](../async/channel/README.md), [select](../async/select.md): Go's channel and its `select`, over these structures
- [core: Containers](../core/README.md#containers), [core: Weak containers](../core/README.md#weak-containers): the
  sequential counterparts
- [The modules](../README.md)
