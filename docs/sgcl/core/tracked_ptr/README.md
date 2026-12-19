[sgcl](../../README.md) › [core](../README.md)

# sgcl::tracked_ptr\<T\>

```cpp
#include <sgcl/core/tracked_ptr.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class T>
    class tracked_ptr;
}
```

**Requires [box](../box/README.md) outside a stack or a managed object.**

`sgcl::tracked_ptr<T>` is the pointer the collector follows. It is one word, the address of the object; copying it
is a store of that word and the write barrier, a byte of state on the target. There is no reference count and no
control block: an object lives as long as some `tracked_ptr` in a live object or on a stack, some
[unique_ptr](../unique_ptr/README.md), or a word on a stack reaches it, cycles included, and the collector destroys it in a
later cycle, on a collector thread, when nothing does. What `std::shared_ptr` does by counting, `tracked_ptr` leaves
to the collector, and what `std::shared_ptr` cannot do, a cycle of objects, needs nothing special. It is what a
pointer is in Go or a reference in Java, with the interface of a `std` smart pointer.

The object comes from [make_tracked](../make_tracked.md) as a `unique_ptr`; moving that into a `tracked_ptr` hands the
object to the collector. A `tracked_ptr` converts to a base class, points into the middle of an object (a member,
a base subobject: an alias that keeps the whole object), knows the dynamic type of its object without virtual
functions (`type()`, `is<U>()`, `as<U>()`), and `tracked_ptr<void>` holds any of them; a function that reads
pointers of every type takes `const tracked_ptr<const void>&`, which a `tracked_ptr<T>` binds as itself, the same
word with no pointer made for the call ([operator tracked_ptr\<const void\>&](operator_conv.md)). A move is a copy:
the moved-from pointer keeps its value.

## Rules

- A `tracked_ptr` in the wrong place is asserted by debug builds in the constructor; a release build loses the object
  ([The rules](../README.md#the-rules), 1; [Stack roots](../../../garbage_collector/overview.md#stack-roots)). A global
  root is a `unique_ptr`, to the object or to a managed object holding the `tracked_ptr`, or a
  [root_ptr](../root_ptr/README.md).
- The object held from unmanaged memory is a `std::shared_ptr` from [to_shared](to_shared.md): a
  `unique_ptr` for one owner, a `shared_ptr` for many, a `tracked_ptr` for neither.
- It does not share its storage with data: no `union` with a value, no `std::variant`, no small-buffer
  `std::function` or `std::any` holding one; [variant](../variant/README.md), [any](../any/README.md), [function](../function/README.md) and
  [expected](../expected/README.md) are the ones that keep it apart. A union of two `tracked_ptr`s and
  `std::optional<tracked_ptr<T>>` are fine ([Pointer maps](../../../garbage_collector/overview.md#pointer-maps)).
- It addresses a managed object or a part of it, a member or a base; never an element of a container's buffer
  (`sgcl::vector`, `sgcl::dynamic_array<T>`), and never an object a `unique_ptr` owns. Debug builds assert both.
- A destructor reads the `tracked_ptr` members of its object only through [if_alive](if_alive.md): the
  object dies with everything reachable only from it, in no particular order, on a collector thread
  ([Pointer maps](../../../garbage_collector/overview.md#pointer-maps), [Threads](../../async/README.md#threads)).
- A build with assertions checks that rule ([The rules](../README.md#the-rules), 5). In a destructor the collector
  runs, a construction from a `tracked_ptr` or a raw pointer, an [assignment](operator_assign.md), a
  [reset](reset.md) to a pointer and a [shade](shade.md) assert when the target dies in the same sweep, a store with
  the barrier (an assignment from a `unique_ptr` too) when the word itself lies in a managed object that dies in the
  same sweep, and [operator\*, operator->](operator_deref.md) when the target dies in the same sweep. On every
  thread, the same constructions, assignments, `reset` and `shade`, and [store](store.md) and the constructor with
  `barrier::off`, assert when the target dangles: its object destroyed or its slot free. [get](get.md),
  [operator bool](operator_bool.md) and the [comparisons](operator_cmp.md) are not checked: they raise no state, the
  memory of a child that dies in the same sweep stays valid until the sweep ends, so a destructor may read through
  `get()` a child that nothing else destroys, and [if_alive](if_alive.md) is built on `get()`; `store` and the
  constructor with `barrier::off` raise no state either, so they check only the dangling target.
- A `tracked_ptr` written by one thread and read by another needs [atomic](../atomic.md) or
  [atomic_ref](../atomic_ref.md), or the program's own synchronization. The word itself is atomic: a race is never a
  torn pointer; but a plain copy that races with a store may copy an object the store left unreferenced, which the
  collector may free before the copy's barrier runs (a build with assertions stops at "a copy of a dangling pointer"):
  a word another thread writes is read through `atomic` or `atomic_ref`, whose load holds the object by the thread's
  hazard pointer ([The rules](../README.md#the-rules), 6).

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type pointed to: an object type, `const` or not, or `void`. Not an array: `tracked_ptr<T[]>` is declared but not defined ([Specializations](#specializations)). |

## Member types

| Type | Definition |
|---|---|
| `element_type` | `T`; `void` for `tracked_ptr<void>` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](tracked_ptr.md) | constructs the pointer |
| `(destructor)` | clears the word; the object is left to the collector |
| [operator=](operator_assign.md) | assigns the pointer |

#### Modifiers

| Function | Description |
|---|---|
| [reset](reset.md) | replaces the pointer with null or a raw one |
| [swap](swap.md) | exchanges two pointers |
| [store](store.md) | stores the word without the write barrier, for a copy of an immutable node |
| [shade](shade.md) | the write barrier for the target, on demand |

#### Observers

| Function | Description |
|---|---|
| [get](get.md) | the raw pointer |
| [operator\*, operator->](operator_deref.md) | the object |
| [operator bool](operator_bool.md) | checks whether the pointer is not null |
| [operator tracked_ptr\<void\>&](operator_conv.md) | the same word without its type: what the containers of pointers store |
| [operator tracked_ptr\<const void\>&](operator_conv.md) | the same word as a `tracked_ptr<const void>`: what a parameter `const tracked_ptr<const void>&` binds, no pointer constructed |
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
| [operator==, operator\<=\>](operator_cmp.md) | compare the addresses, with another pointer or with `nullptr` |
| [static_pointer_cast, const_pointer_cast, dynamic_pointer_cast](pointer_cast.md) | the casts of `std::shared_ptr`, to an alias of the same object |
| `operator<<` | writes the address to a `std::ostream`, as `s << p.get()` |

## Deduction guides

```cpp
template<typename T>
tracked_ptr(T*) -> tracked_ptr<T>;

template<typename T>
tracked_ptr(tracked_ptr<T>) -> tracked_ptr<T>;

template<typename T>
tracked_ptr(unique_ptr<T>&&) -> tracked_ptr<T>;

template<class T>
tracked_ptr(const root_ptr<T>&) -> tracked_ptr<T>;
```

`tracked_ptr p = make_tracked<T>(...)` is a `tracked_ptr<T>`; the explicit argument is needed only where the
deduction would pick another type, a base class or a null initializer, or for a member declaration.

## Specializations

- `tracked_ptr<T[]>` is declared but not defined: managed arrays belong to the containers ([vector](../vector/README.md),
  [array](../array/README.md)).
- `std::hash<tracked_ptr<T>>` is the hash of the address, `std::hash<T*>`. A `tracked_ptr` can be the key of an
  `sgcl::map` or `set` (not of a `std` one, where it would live in unmanaged memory).
- `atomic<tracked_ptr<T>>` and `atomic_ref<tracked_ptr<T>>` are the atomics of the word ([atomic](../atomic.md),
  [atomic_ref](../atomic_ref.md)).

## Complexity

Every operation is constant. A construction registers the calling thread with the collector on first contact (one
thread-local load), stores the word with the barrier, and checks, in a debug build, that the pointer lives where
the rules allow and addresses what they allow. An assignment is one store with the barrier, no temporary. A debug
build also checks a construction from a pointer, an assignment, a `reset` to a pointer and a `shade` against the
sweep and against a dangling target, and a store with `barrier::off` against a dangling target ([Rules](#rules)):
the sweep costs a relaxed load of one global count while no sweep runs destructors, the dangling test a read of the
target's page and slot state; `*` and `->` cost the load of the count. A build without assertions has none of these
checks: its code is the same as without them.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Shape {
    virtual ~Shape() = default;
    virtual double area() const = 0;
};

struct Circle : Shape {
    explicit Circle(double r) : r(r) {}
    double area() const override { return 3.14159 * r * r; }
    double r;
};

struct Node {
    explicit Node(int id) : id(id) {}
    int id;
    tracked_ptr<Node> next;
};

int main() {
    // a ring of three nodes: a cycle, collected like anything else
    tracked_ptr a = make_tracked<Node>(1);
    a->next = make_tracked<Node>(2);
    a->next->next = make_tracked<Node>(3);
    a->next->next->next = a;
    tracked_ptr b = a->next;  // a second root into the ring
    a = nullptr;              // the ring lives on through b
    println("{}", b->next->next->next == b);

    // a base class and the dynamic type
    tracked_ptr<Shape> shape = make_tracked<Circle>(2);
    println("area {}", shape->area());
    if (tracked_ptr circle = shape.as<Circle>()) {
        println("radius {}", circle->r);
    }

    // an alias into a member keeps the whole object
    tracked_ptr id(&b->id);
    b = nullptr;
    println("id {}", *id);
}
```

Output:

```text
true
area 12.56636
radius 2
id 2
```

## See also

- [unique_ptr](../unique_ptr/README.md): the owner `make_tracked` returns
- [make_tracked](../make_tracked.md): creates a managed object
- [weak_ptr](../weak_ptr/README.md): a pointer that keeps nothing alive
- [root_ptr](../root_ptr/README.md): a root that lives anywhere
- [atomic](../atomic.md), [atomic_ref](../atomic_ref.md): a `tracked_ptr` shared between threads
- [collector](../collector/README.md): `force_collect` and the counting functions
- [README: Pointers](../README.md#pointers), [README: The rules](../README.md#the-rules),
  [Pointer maps](../../../garbage_collector/overview.md#pointer-maps),
  [Stack roots](../../../garbage_collector/overview.md#stack-roots), [Threads](../../async/README.md#threads)
