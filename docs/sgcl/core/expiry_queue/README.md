[sgcl](../../README.md) › [core](../README.md)

# sgcl::expiry_queue\<T\>

```cpp
#include <sgcl/core/expiry_queue.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class T>
    class expiry_queue;
}
```

**Requires [box](../box/README.md) outside a stack or a managed object.**

An `expiry_queue<T>` tells the program, on a thread of its choosing, which of the objects it watches are gone.
[watch(object)](watch.md) makes a node for the object, 16 bytes, and keeps nothing: no table of what is watched, and
nothing alive. The cycle that finds the object unreachable settles the object's weak pointers, hands the node to the
queue, then sweeps the object, its destructor as ever. [pop()](pop.md) returns the oldest of them as an expired
[weak_ptr](../weak_ptr/README.md), and [drain(f)](drain.md) calls `f` with each. What is handed out names no object:
its object is dead, and no `lock()` of any weak pointer returns it. It is a key: it equals every other expired weak
pointer of that object, so the program erases with it what it kept for the object in the containers keyed by weak
pointers (a `map` of weak pointers, a [weak_map](../weak_map/README.md)); what else the program needs of the object (a
handle, a name, an id) it keeps beside the key.

The difference from a destructor: a destructor runs on the collector's threads under
[the rules of destructors](../README.md#the-rules) (rule 5: no peer through anything but `if_alive()`), and only for
the object's own members. `f` runs on a thread of the program's choosing and may touch anything the program has, but
sees no object. The difference from Java's `Cleaner` and Go's `runtime.AddCleanup`: those run the cleanup on a thread
of the runtime's, a function for each object; here the program says where and when, with one function for the whole
queue, and a function of its own for each object is the program's map of functions keyed by the weak pointer
([drain](drain.md) shows one). Like them, the cleanup gets what was set aside for it, never the object.

## Rules

- `f` runs on the thread that calls `drain()`, at that moment: no collector thread, none of the rules of destructors.
  It gets a `const weak_ptr<T>&`, expired: `lock()` gives null. A new object made at the same address is never equal
  to it, but two expired weak pointers of two objects that lay one after the other at one address are equal
  ([operator==](../weak_ptr/operator_cmp.md), Notes).
- The object's weak pointers are all expired when it is handed out, so the key erases the entries made with any of
  them. A weak pointer the program finds expired by itself, inside a cycle that is still settling the object's weak
  pointers, may not yet equal the object's other weak pointers: one that is a moment from expiring is not equal to it.
- The publication stands before the sweep: a `pop()` or `drain()` running while that cycle sweeps may hand out the
  key of an object whose destructor has not run yet. `f` relies on nothing the destructor does.
- `watch()` may be called from any threads at once, also while another thread reads the queue; `pop()`, `drain()` and
  `empty()` belong to one thread at a time. `clear()`, a move and an assignment are the program's to keep apart from
  every other call, as for any object.
- The objects leave in the order of the cycles that swept them; the objects of one cycle in the order of their nodes
  in memory, which is not the order of `watch()`.
- An object is handed out once for every `watch()` of it: watched twice, twice; watched by two queues, once by each.
  An observation is not withdrawn: what the program no longer wants it skips when the key comes.
- A weak pointer handed out is the program's to keep: it holds its node, 16 bytes, and nothing else.
- An object a word of a stack still names is reachable: it is handed out with the first cycle after that word is
  overwritten ([Stack roots](../../../garbage_collector/overview.md#stack-roots)).
- Movable, not copyable. A moved-from queue is a new empty queue. A queue that is gone calls nothing: its container
  and the nodes still watching are freed by the next cycle that finds them unreachable. Nothing is called at the
  process's end either.

## How it works

A node is two words: a pointer, and the watched object's address in a word that is a weak pointer's cell, marked as
watching. While it watches, the pointer names the queue's container; nothing points to the node. After a cycle has
settled its weak pointers, the collector reads every watching node once, on its own thread, young cycles too: a node
whose container the cycle keeps is kept (it does not keep the container); a node whose object the cycle sweeps is published: its
word becomes the word of an expired weak pointer of the object, and it is linked behind the nodes published earlier.
The container's head is one atomic word: the collector takes the list out, links the cycle's nodes behind its last
node and stores the head; `pop()` takes the whole list by one exchange and keeps it under a pointer of the queue
object, from which the next calls read without touching the head. A `watch()` costs one allocation of 16 bytes and
the tests a copy of a pointer makes of two states, the container's and the object's: a cycle that has begun neither
reads nor frees a node made after its start, so it keeps the node's container and object too, and the queue may let go
of its container (`clear()`, a move) at once. The collector's work is linear in the nodes that watch,
every cycle, for as long as their objects live and their queue does: a full collection of a million watched objects
took about 8 ns an object more than of the same objects unwatched, the walk's read of each node and the node's own
place in the marking and the sweep (32 against 23 ns an object: `benchmarks/core/expiry_queue.cpp`, the cases `walk`
and `collect_live`); the reader's work is linear in what expired, with no allocation, and a queue with nothing
expired costs one read of a word.
[collector::statistics](../collector-statistics.md) counts the nodes still watching (`expiry_watching`) and those
published (`expiry_published`). When an object becomes unreachable, it is handed out with the cycle that sweeps it: an
object made before a cycle began, and marked by it, waits for the next full cycle; one made while a cycle ran may be
swept by the next cycle, young or full.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type of the watched objects: any type a `weak_ptr` points to; an array type is refused at compile time, as `weak_ptr` refuses it. |

## Member types

| Type | Definition |
|---|---|
| `element_type` | `tracked_ptr<T>::element_type` |
| `weak_type` | `weak_ptr<T>`: what `pop()` returns and the function gets |
| `size_type` | `size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](expiry_queue.md) | constructs an empty queue, or takes the container of another over |
| `(destructor)` | lets go of the container; nothing is called |
| [operator=](operator_assign.md) | lets go of the container held, then takes the container of another over |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether no expired weak pointer waits |

#### Modifiers

| Function | Description |
|---|---|
| [watch](watch.md) | watches an object: a node made for it |
| [pop](pop.md) | the oldest expired weak pointer not handed out yet |
| [drain](drain.md) | calls a function with every expired weak pointer not handed out yet |
| [clear](clear.md) | drops every observation and every expired weak pointer not handed out |

## Complexity

- `watch`, `pop`, `empty`, `clear`, a move: constant.
- `drain`: linear in the weak pointers handed out, plus the calls of `f`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Texture {
    int id;
};

// What the program keeps beside each texture, keyed by its weak pointer,
// and the queue that tells it which textures are gone
struct Registry {
    map<weak_ptr<Texture>, int> gpu_handles;
    expiry_queue<Texture> gone;
    vector<int> released;

    void add(const tracked_ptr<Texture>& texture, int handle) {
        gpu_handles.try_emplace(weak_ptr<Texture>(texture), handle);
        gone.watch(texture);
    }

    // On the thread and at the moment the program chooses
    size_t release_the_gone() {
        return gone.drain([this](const weak_ptr<Texture>& expired) {  // a key, expired: no object
            auto it = gpu_handles.find(expired);
            released.push_back(it->second);
            gpu_handles.erase(it);
        });
    }
};

// Run on a thread of its own: no word of the objects stays on main's stack
static void add_three(Registry& registry, tracked_ptr<Texture>& kept) {
    for (int id : range(1, 4)) {
        tracked_ptr texture = make_tracked<Texture>(id);
        registry.add(texture, id * 10);
        if (id == 2) {
            kept = texture;
        }
    }
}

int main() {
    Registry registry;
    tracked_ptr<Texture> kept;
    thread([&] { add_three(registry, kept); }).join();
    println("{} {}", registry.release_the_gone(), registry.gpu_handles.size());  // no cycle has found anything yet

    collector::force_collect(true);  // optional, for the demonstration
    size_t count = registry.release_the_gone();
    registry.released.sort();  // inside one cycle the order is the nodes' order in memory
    println("{} {} {} {}", count, registry.released, registry.gpu_handles.size(), registry.gone.empty());
}
```

Output:

```text
0 3
2 [10, 30] 1 true
```

## See also

- [weak_ptr](../weak_ptr/README.md): what is handed out, and [its comparisons](../weak_ptr/operator_cmp.md)
- [weak_map](../weak_map/README.md), [weak_set](../weak_set/README.md): for what needs no function, the metadata or the
  registry that forgets an object by itself, each over an expiry queue of its own; erased by a published key too
- [collector::statistics](../collector-statistics.md): `expiry_watching`, `expiry_published`
- [collector](../collector/README.md): `force_collect(true)`, used above to make the cycle happen at once
- README: [The rules](../README.md#the-rules), [Stack roots](../../../garbage_collector/overview.md#stack-roots)
- `tests/containers/expiry_queue.cpp`: every behaviour above, checked
