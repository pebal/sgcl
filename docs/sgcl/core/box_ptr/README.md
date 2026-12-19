[sgcl](../../README.md) › [core](../README.md)

# sgcl::box_ptr\<T\>

```cpp
#include <sgcl/core/box_ptr.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class T>
    class box_ptr;
}
```

`sgcl::box_ptr<T>` is a shared pointer to a managed object that lives anywhere: a `tracked_ptr` where the collector
reads the memory, a [root_ptr](../root_ptr/README.md) everywhere else, decided by its own address. On the stack of a
thread, inside a managed object, a buffer of a container or a coroutine's frame it is a traced word, which the
collector follows as it follows a `tracked_ptr`: an object that reaches back to the `box_ptr` holding it is an
ordinary cycle, collected once nothing else reaches it. In unmanaged memory (a `std` container, `new` memory, a
global or a `static`, an exception object) it holds its object through a cell, as a `root_ptr` does. One word in
either form. A copy shares the object, a move leaves the source null, and it may be null.

It is the pointer of a handle that may lie anywhere, the way the library holds its own: a task's frame
([frame_ptr](../frame_ptr/README.md)) and the error of a [bad_expected_access](../bad_expected_access/README.md). Against
`root_ptr`, which is a root wherever it lies and so keeps a cycle it is part of (a leak, unless it is an object
holding itself until its work ends), a `box_ptr` is a root only where nothing else could hold its object; against [box](../box/README.md), which holds a value of its own, it shares an
object made elsewhere. Go has no such type: its collector scans every place a pointer can lie.

## Rules

- A `box_ptr` lives anywhere. In managed memory and on a stack it is traced, so it may be part of a cycle; in
  unmanaged memory it is a root, and an object that reaches back to it from there stays alive as long as it does.
  That includes unmanaged memory a managed object owns: a `std::vector<box_ptr<T>>` member of a managed object `M`
  is a vector of roots, and a target that reaches `M` keeps `M`, and itself, alive for good. Inside a managed
  object hold them in a container of the library (`sgcl::vector<box_ptr<T>>`), where they are traced.
- Managed memory here is an object or an element built as itself, never the raw bytes of a managed buffer used as
  storage (a `box_ptr` built by placement `new` in a `make_tracked<array<std::byte, N>>()` arena): the collector
  reads no words there, as for a `tracked_ptr` ([The rules](../README.md#the-rules), 1).
- The destructor nulls a traced word, as a `tracked_ptr`'s does, so a dead `box_ptr` in memory the collector still
  reads (a `std::optional` reset inside a managed object, a dead slot of a running frame) keeps nothing alive.
- Its form is decided by every constructor, the move constructor included, and kept for its life: an assignment
  stores into the word of its form. A `box_ptr` is moved by its move constructor, never by a copy of its bytes.
- The object it points at is reachable while the `box_ptr` holds it; dropping the last reference lets the next
  cycle collect it.
- Threads share a `box_ptr` the way they share a `tracked_ptr`: one written by one thread and read by another needs
  the program's own synchronization, or an `atomic_ref` over [ptr](ptr.md) ([The rules](../README.md#the-rules), 6).
  A `box_ptr` may be destroyed on any thread.
- It addresses an object no `unique_ptr` owns, as a `tracked_ptr` does ([The rules](../README.md#the-rules), 4).
- The constructor registers the thread with the collector, as a `tracked_ptr`'s does.
- A destructor reads its `box_ptr` members only through [if_alive](if_alive.md), and a build with assertions checks it
  as a `tracked_ptr`'s ([tracked_ptr: Rules](../tracked_ptr/README.md#rules);
  [The rules](../README.md#the-rules), 5), through the `tracked_ptr` of its form. In a destructor the collector
  runs, a copy, a move, an [assignment](operator_assign.md), a [reset](reset.md) to a pointer and a
  [shade](shade.md) assert when the target dies in the same sweep, a store with the barrier when the `box_ptr` lies
  in a managed object that dies in the same sweep, and [operator\*, operator->](operator_deref.md) when the target
  dies in the same sweep. On every thread, the same operations, and [store](store.md) and the constructor with
  `barrier::off`, assert when the target dangles: its object destroyed or its slot free. [get](get.md),
  [operator bool](operator_bool.md) and the [comparisons](operator_cmp.md) are not checked, as a `tracked_ptr`'s are
  not. A `box_ptr` in unmanaged memory holds its target through a root, which never dies in a sweep, and its cell
  never dies in one either: a copy from it never meets the sweep's checks, and a store into it asserts only for a
  dying target.

## How it works

Every constructor tests the address of the `box_ptr`: two ranges, the managed heap and the stack of the calling
thread. Where either holds it, its word is the pointer, stored with the barrier of a `tracked_ptr`. Anywhere else
the constructor takes a cell from the thread's cell allocator, as a `root_ptr`'s constructor does
([how it works: the cells](../../../garbage_collector/how-it-works.md#the-cells-of-the-root_ptrs)), and the word
holds the cell's address with its highest bit (63) set; the destructor gives the cell back. A read tests that bit
and reads the word or the cell; a store does the same and stores with the barrier. No assignment allocates.

The tag is the highest bit because the traced word holds the target's address as it is, and that address may be odd:
a `tracked_ptr` addresses a part of an object as well as the object, so a `box_ptr<char>` to a `char` member at an
odd offset holds a word whose lowest bit is set. No address of a user process has bit 63 set: on x86-64 (Linux, macOS,
Windows x64) user space is the lower half of the canonical addresses, every bit from 47 up clear (from 56 up with
five-level paging); on arm64 it is the lower half of the address space (bit 55 clear), memory tagging takes bits 56
to 59, and pointer authentication is not applied to data pointers in user processes. Every address a `box_ptr`
stores is besides one of the managed heap, which the library maps itself and never tags, so the top byte a
program may use under top-byte-ignore is clear there too. Debug builds assert it of every address a `box_ptr`
stores.

What it costs: one word; the test of two ranges per constructor; in unmanaged memory a cell per `box_ptr`, null
included (it may be assigned to later), and one indirection per access; the test of the highest bit per access. A move
in unmanaged memory takes a cell of its own (no move takes another `box_ptr`'s cell). Where the place is known
and is always unmanaged memory, a `root_ptr` says it in its type with no test; where it is always a stack or a
managed object, a `tracked_ptr` is one word with no test at all.

In a build with assertions every copy, store and dereference also makes the checks of a `tracked_ptr` against the
word of its form ([Rules](#rules)), at their cost ([tracked_ptr: Complexity](../tracked_ptr/README.md#complexity)).
A build without assertions has none of them: its code is the same as without them.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type pointed to: an object type, `const` or not, or `void`. |

## Member types

| Type | Definition |
|---|---|
| `element_type` | `T` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](box_ptr.md) | decides the form and stores the pointer |
| `(destructor)` | gives the cell back, in unmanaged memory |
| [operator=](operator_assign.md) | stores another pointer |

#### Modifiers

| Function | Description |
|---|---|
| [reset](reset.md) | stores null, another pointer or a raw one |
| [swap](swap.md) | exchanges the pointers of two `box_ptr`s; each keeps its form |
| [store](store.md) | stores the word without the write barrier, for a copy of an immutable node |
| [shade](shade.md) | the write barrier for the target, on demand |

#### Observers

| Function | Description |
|---|---|
| [get](get.md) | the raw pointer |
| [operator\*, operator->](operator_deref.md) | the object |
| [operator bool](operator_bool.md) | checks whether the pointer is not null |
| [ptr, operator tracked_ptr\<T\>&](ptr.md) | the `tracked_ptr` the object is held by |
| [operator box_ptr\<void\>&](operator_conv.md) | the same word without its type |
| [if_alive](if_alive.md) | the pointer, or null when its target dies in the same sweep: for destructors |
| [to_shared](to_shared.md) | the object as a `std::shared_ptr`, held from unmanaged memory |

#### Dynamic type

| Function | Description |
|---|---|
| [type](type.md) | the type the object was created with |
| [is](is.md) | checks whether the object was created as a given type |
| [as](as.md) | the pointer to the whole object as a given type, or null |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator\<=\>](operator_cmp.md) | compare the addresses, with a `box_ptr`, a `tracked_ptr` or `nullptr` |
| [static_pointer_cast, const_pointer_cast, dynamic_pointer_cast](pointer_cast.md) | the casts of `std::shared_ptr`, to an alias of the same object |
| [swap](swap.md) | exchanges the pointers of two `box_ptr`s |
| `operator<<` | writes the address to a `std::ostream`, as `s << p.get()` |

## Deduction guides

```cpp
template<class T>
box_ptr(tracked_ptr<T>) -> box_ptr<T>;

template<class T>
box_ptr(unique_ptr<T>&&) -> box_ptr<T>;
```

## Specializations

`std::hash<box_ptr<T>>` is the hash of the address, `std::hash<const void*>`.

## Complexity

Every operation is constant.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <vector>

using namespace sgcl;

// a parent and its children, each child pointing back: a cycle through
// box_ptrs inside managed objects, collected as any other
struct Node {
    string name;
    box_ptr<Node> parent;
    vector<box_ptr<Node>> children;
};

void build(std::vector<box_ptr<Node>>& roots) {
    roots.push_back(make_tracked<Node>(string("root")));
    tracked_ptr child = make_tracked<Node>(string("child"));
    child->parent = roots[0];
    roots[0]->children.push_back(child);
}

int main() {
    std::vector<box_ptr<Node>> roots;  // unmanaged memory: each holds its tree through a cell
    build(roots);
    const box_ptr<Node>& child = roots[0]->children[0];
    println("{} {}", child->name, child->parent->name);
    roots.clear();  // nothing else holds the tree: the next cycle collects it
}
```

Output:

```text
child root
```

## See also

- [box](../box/README.md): a value of its own, that lives anywhere
- [root_ptr](../root_ptr/README.md): a root wherever it lies
- [tracked_ptr](../tracked_ptr/README.md): the pointer it holds its object by
- [frame_ptr](../frame_ptr/README.md): a coroutine's frame held the same way
- [README: The rules](../README.md#the-rules)
- `tests/core/box_ptr.cpp`: every behaviour above, checked
