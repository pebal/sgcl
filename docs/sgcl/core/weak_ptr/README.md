[sgcl](../../README.md) › [core](../README.md)

# sgcl::weak_ptr\<T\>

```cpp
#include <sgcl/core/weak_ptr.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class T>
    class weak_ptr;
}
```

**Requires [box](../box/README.md) outside a stack or a managed object.**

`sgcl::weak_ptr<T>` is a pointer that keeps nothing alive: the object lives as long as something else reaches it
through [tracked_ptr](../tracked_ptr/README.md)s or a [unique_ptr](../unique_ptr/README.md), and [lock](lock.md) says whether
it still does. `lock()` is the object as a `tracked_ptr` while it is reachable, and null once a cycle has found it
unreachable; [expired](expired.md) is the same question without the pointer. It is what `std::weak_ptr` is
to `std::shared_ptr`, without the counts, and what Go's `weak.Pointer` is to a pointer: a back pointer, a cache
entry, an observer that must not extend a lifetime.

It is one word: a `tracked_ptr` to a small cell on the managed heap that holds the target's address as a word the
collector reads instead of tracing. A `weak_ptr` made from a strong pointer allocates a cell of its own (8 bytes);
copies share it, and the cell is collected with the last copy. Once the object is gone the cell keeps its address
with a bit that says it expired, so an expired `weak_ptr` still compares, hashes and orders as it did: it stays the
key of the entries made for its object, and erases them ([operator==, operator\<=\>](operator_cmp.md)). It names
nothing: the address is never followed again, and a new object made there is never equal to it. Unlike `std::weak_ptr`, a `weak_ptr` converts to another
`weak_ptr` only of its own type with `const` added: a base may lie at an offset that only the live object gives, so a
`weak_ptr` of a base is made from a strong pointer (`weak_ptr<Base>(w.lock())`), and no conversion locks the object
behind the program's back ([(constructor)](weak_ptr.md), Notes). That word is a `tracked_ptr`, so a `weak_ptr` lives where
one may (a [root_ptr](../root_ptr/README.md) holds one anywhere). The expiry is a phase of the cycle, after the marking and
before the sweep, in two steps. When the marking has found everything strong pointers reach, the collector blocks
every `weak_ptr` whose object it did not reach: `lock()` then returns null. A `lock()` that got its object just
before the block keeps it, and the collector marks that object and all it holds. When nothing more is found, each
blocked `weak_ptr` is decided once: its object was not reached, and it is expired for good; or its object was taken
back, and it names the object again. So an expired `weak_ptr`'s object is dead, `lock()` never hands out an object
the sweep will destroy or the slot it will be reused for, and every `weak_ptr` to a living object locks again once
the cycle has settled. In between, `lock()` may return null for an object that lives: it was unreachable for a
moment, and another `lock()` took it, or an object that holds it, back. `expired()` is false then. Between the
object becoming unreachable and the cycle that notices, `lock()` still returns it: the lag of any garbage collector.

## Rules

- It addresses an object no `unique_ptr` owns: a `tracked_ptr` cannot address one either, and the owner's delete
  would leave the cell dangling. Debug builds assert it.
- Threads share a `weak_ptr` the way they share a `tracked_ptr`: one written by one thread and read by another needs
  the program's own synchronization ([The rules](../README.md#the-rules), 6). `lock()` and the comparisons are safe
  against the collector deciding the cell at the same time.
- In a destructor, a `weak_ptr` member is a `tracked_ptr` member: the cell may be dying in the same sweep, so it is
  not to be read there ([The rules](../README.md#the-rules), 5). A `weak_ptr` made or assigned from a strong pointer
  gives its object the state a copy of the pointer would: in a destructor the collector runs, a build with
  assertions stops at one made to an object that dies in the same sweep, as at a copy, and on every thread at one
  made to a dangling object, destroyed or with its slot free.
- A `weak_ptr` in a cycle does not keep it: two objects pointing at each other through a `tracked_ptr` and a
  `weak_ptr` are collected when nothing else reaches them.

## How it works

A `weak_ptr` made from a strong pointer, by the constructor or the assignment, allocates its cell, writes the
object's address into it, and then gives the object the state that a copy of the strong pointer would give it, the
write barrier's. The cycle running while the cell is made may not see the cell at all, since the collector learns of
a thread's new pages of cells when a cycle starts; the state keeps that cycle from destroying an object whose cell it
cannot decide. So an object a `weak_ptr` is made to while a cycle runs is kept by that cycle, even when its last
strong pointer is dropped at once, as one a pointer was copied to then. An object the cycle registered, one made
before the cycle began, is marked by it, and the young cycles after it keep the mark, so with nothing else holding
it, it lives until the end of the next full cycle (the next cycle, in a build with full cycles only), which finds it
unreachable and expires its cell. An object made while the cycle runs is not registered by it, and its state needs no
store: the next cycle registers it, and the first later cycle, young or full, that finds it unreachable collects it
and expires its cell. A copy, a move or an assignment from another `weak_ptr` shares the cell: no allocation and no
state.

[lock](lock.md) reads the cell, holds the object by the thread's hazard pointer, reads the cell once more, and then
builds the `tracked_ptr` it returns, whose write barrier gives the object the state a copy of a pointer gives; it
writes nothing into the cell. The cycle decides the cells in two steps. When its marking has found everything, it
blocks the word of every cell whose object it did not reach, a bit beside the address, and then reads the threads'
hazard pointers and the objects' states once more: an object a `lock()` was taking is found there and marked, with
all it holds, and the marking goes on. When the marking finds nothing more, each blocked cell is settled once,
before anything is swept: the expiry bit where its object is still unmarked, the plain address back where it was
marked. So either the cycle sees the lock's hazard, or the lock's second read finds the block, and the lock returns
null. An expired cell is never written again, so a `lock()` that reads the bit returns at once, and the walk of a
later cycle leaves the cell before it reads anything at its address.

Making one costs one managed allocation, the cell of 8 bytes, and the write barrier's test of the object's state.
The test stores nothing when the object was made or given a pointer since the latest cycle began, a new object among
them; for an object made before that and not touched since, it stores the state, once per object and cycle, as a
copy of a pointer to it would, and the collector retires the states of its page as after such a copy. A copy,
[expired](expired.md) and the collector's pass over the cells set no state of the object; [lock](lock.md) sets the
one its `tracked_ptr` sets, as any copy of a pointer. A lock allocates nothing, waits for nothing and writes no cell:
two reads of the cell, the hazard pointer set and cleared, and the barrier's test. The collector pays two stores on
each cell whose object it finds unreachable, the block and the settling, once, and nothing more for the cell of a
live object or an expired one. It keeps the blocked cells in a list of its own, up to 65 536 of them (512 KB); a
cycle that blocks more finds them by a second pass over the cells. The comparisons and the hash read the cells' words and
nothing else: no lock, no state. The figures are on [Benchmarks: Weak pointers](../benchmarks.md#weak-pointers).

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type pointed to: an object type, `const` or not, or `void`. |

## Member types

| Type | Definition |
|---|---|
| `element_type` | `T` |
| `pointer_type` | `tracked_ptr<T>`, what [lock](lock.md) returns |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](weak_ptr.md) | constructs the pointer, a cell of its own or a shared one |
| `(destructor)` | drops the cell; the cell is collected with its last copy |
| [operator=](operator_assign.md) | assigns the pointer |

#### Modifiers

| Function | Description |
|---|---|
| [reset](reset.md) | drops the cell |
| [swap](swap.md) | exchanges the cells of two pointers |

#### Observers

| Function | Description |
|---|---|
| [lock](lock.md) | the object as a `tracked_ptr`, or null once a cycle found it unreachable |
| [expired](expired.md) | checks whether the object is dead: a cycle found it unreachable and settled |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator\<=\>](operator_cmp.md) | compares two weak pointers by their object, alive or gone, or one with a strong pointer or `nullptr` |
| [swap](swap.md) | exchanges the cells of two pointers |

## Deduction guides

```cpp
template<class T>
weak_ptr(const tracked_ptr<T>&) -> weak_ptr<T>;

template<class T>
weak_ptr(const root_ptr<T>&) -> weak_ptr<T>;
```

`weak_ptr w = item` is a `weak_ptr<T>` for a `tracked_ptr<T> item`. The explicit argument is needed for a base
class, an empty `weak_ptr` or a member declaration.

## Specializations

- `std::hash<weak_ptr<T>>` hashes the object's address alone: the same for every weak pointer to one object, before
  and after the object is gone, so a weak pointer is the key of an `sgcl::map`, `set` or `multimap` and is found in
  its bucket after the expiry. It differs from `std::hash<tracked_ptr<T>>`: its top bit is set, so a hash kept in a
  node is never taken for a heap address.

## Complexity

Every operation is constant. A `weak_ptr` made or assigned from a strong pointer allocates its cell and sets the
object's state; a copy shares the cell and allocates nothing ([Benchmarks: Weak pointers](../benchmarks.md#weak-pointers)).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// a tree owned downward, with back pointers that keep nothing: dropping a
// parent never keeps it alive through its children
struct Node {
    explicit Node(int id) : id(id) {}
    int id;
    vector<tracked_ptr<Node>> children;
    weak_ptr<Node> parent;
};

tracked_ptr<Node> add_child(const tracked_ptr<Node>& parent, int id) {
    tracked_ptr child = make_tracked<Node>(id);
    child->parent = parent;
    parent->children.push_back(child);
    return child;
}

void print_path(const tracked_ptr<Node>& node) {
    print("{}", node->id);
    for (tracked_ptr n = node->parent.lock(); n; n = n->parent.lock()) {
        print(" {}", n->id);
    }
    println();
}

int main() {
    tracked_ptr root = make_tracked<Node>(0);
    tracked_ptr branch = add_child(root, 1);
    tracked_ptr leaf = add_child(branch, 2);
    print_path(leaf);

    root = nullptr;  // the branch's back pointer expires, the leaf's still locks
    collector::force_collect(true);  // optional, for the demonstration
    println("{} {}", branch->parent.expired(), leaf->parent.lock() == branch);
    print_path(leaf);
}
```

Output:

```text
2 1 0
true true
2 1
```

## See also

- [tracked_ptr](../tracked_ptr/README.md), [unique_ptr](../unique_ptr/README.md), [make_tracked](../make_tracked.md)
- [weak_map](../weak_map/README.md), [weak_set](../weak_set/README.md): containers keyed by objects they do not keep alive
- [expiry_queue](../expiry_queue/README.md): an expired `weak_ptr` of each object it watches, handed out once the
  object is gone
- [collector](../collector/README.md): `force_collect`
- [Benchmarks: Weak pointers](../benchmarks.md#weak-pointers)
- [README: Pointers](../README.md#pointers), [README: The rules](../README.md#the-rules)
