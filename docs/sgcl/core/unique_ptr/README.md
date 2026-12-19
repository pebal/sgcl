[sgcl](../../README.md) › [core](../README.md)

# sgcl::unique_ptr\<T\>

```cpp
#include <sgcl/core/unique_ptr.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class T>
    class unique_ptr;   // derives from std::unique_ptr<T, deleter_type>
}
```

`sgcl::unique_ptr<T>` is what [make_tracked](../make_tracked.md)`<T>(...)` returns: a `std::unique_ptr` whose object
lives on the managed heap and whose deleter destroys it there. It behaves like any `std::unique_ptr`: sole owner,
move-only, the object destroyed at scope exit, deterministically, on the thread that drops it. What it adds is the
collector's side of the deal: while a `unique_ptr` owns an object, that object is a root, and so is everything
reachable from it; and the `unique_ptr` converts into a [tracked_ptr](../tracked_ptr/README.md), after which the object
belongs to the collector, destroyed when nothing reaches it any more. Go has no such owner: there every object is
the collector's, as here every object handed to a `tracked_ptr` is.

In the collector's terms a `unique_ptr` is an owner, as a `std::unique_ptr` is, and not a `tracked_ptr` with one
owner. It alone decides when its object dies, so the collector never destroys the object while a `unique_ptr` owns
it: that is what being a root means, and it holds wherever the `unique_ptr` lies, inside a managed object too. The
object is reachable by its own state, whatever points at it, or nothing; the collector does not take the
`unique_ptr` for a reference that may turn out unreachable. For a `unique_ptr` member this works both ways. A holder
that nothing reaches is collected as usual, and its destructor destroys the member's object ([Rules](#rules)). But
an object owned by a member that reaches back to its holder, by a `tracked_ptr` directly or through other objects,
keeps the holder alive: the owned object is a root and the holder is reachable from it, so the holder's destructor
never runs to end it. A `unique_ptr` member is therefore for a part that is the holder's alone and never reaches
back to it; anything that may point back, or be shared, is held by a `tracked_ptr` member. The one deliberate
cycle is an object holding its own `unique_ptr` in a field of its own, to stay alive with nobody else referring
to it until it clears the field ([root_ptr: Rules](../root_ptr/README.md#rules)).

The class derives publicly from `std::unique_ptr` with a deleter of the library's own (`deleter_type`), so `get()`,
`release()`, `reset()`, `swap()`, `operator*`, `operator->`, `operator bool`, the comparisons and `std::hash` are the
standard ones. On top it has the dynamic type of its object (`type()`, `is<U>()`, `as<U>()`), a conversion to
`unique_ptr<void>&`, and the three pointer casts as free functions. There is no constructor from a raw pointer: an
object enters a `unique_ptr` through `make_tracked`, and leaves it for another only through a pointer an earlier
`release()` gave back ([Rules](#rules)).

## Rules

- A `unique_ptr` may live anywhere: on a stack, inside a managed object, in `new`/`malloc` memory, a `std`
  container, a global or a `thread_local`. The object it owns is a root by its state, wherever its owner is. A
  global root is a `unique_ptr` ([The rules](../README.md#the-rules)); its object dies with the static destructors,
  after the main thread has stopped the collector, and may still make objects and copy pointers then. A
  `thread_local` `unique_ptr` of another thread is destroyed with that thread's other `thread_local`s, in the
  reverse order of their construction: one constructed before the thread's first contact with the library outlives
  the thread's registration, and its object's destructor may not use the library any more (destroy the object,
  copy no pointer, make none).
- The collector never breaks a cycle through a `unique_ptr`: a member whose object points back at its holder keeps
  the holder alive, as a [root_ptr](../root_ptr/README.md) does, until the member is reset or its object stops
  pointing back (the description says why). Meant, that is an object keeping itself alive while its work lasts, let
  go at every end of the work ([root_ptr: Rules](../root_ptr/README.md#rules)); not meant, it is a leak, and the
  member is a `tracked_ptr`.
- The object a `unique_ptr` owns may not be addressed by a `tracked_ptr` or a [weak_ptr](../weak_ptr/README.md): the owner's
  delete would leave them dangling. Debug builds assert it. Hand the object to the collector first (move the
  `unique_ptr` into a `tracked_ptr`), then take as many pointers as needed ([The rules](../README.md#the-rules), 4).
- A `unique_ptr` adopts a raw pointer, by [reset](reset.md)`(p)` or from a `std::unique_ptr<U, deleter_type>`
  made of one, only when an earlier [release](release.md) of a `unique_ptr` gave it back: that is how ownership
  crosses a raw pointer, a C callback's `void*`. Neither build checks the pointer when it is adopted, and another
  pointer is undefined behaviour when the owner destroys it. The address of an object `tracked_ptr`s hold gets
  its destructor run under them: a build with assertions stops at a copy of one of them made before the slot is
  reused ("a copy of a dangling pointer"); in an optimized build such a copy stores the reachable state over the
  destroyed one, so the object is taken for a live one and a later sweep runs its destructor a second time. For a
  pointer outside the managed heap the page is looked up with no range check, and a destroy function is run and a
  state stored through what that lookup finds, in every build: a crash, or a write into memory that is not the
  library's.
- The destructor destroys the object at once, on the calling thread, like `std::unique_ptr`: its destructor runs,
  and its slot goes back to the managed heap. Anything the object reached through `tracked_ptr`s lives on if
  something else reaches it, and becomes garbage otherwise. A `unique_ptr` member
  of a managed object is destroyed with the object, wherever that happens, on a stack or in a sweep on a collector
  thread; a destructor may use its `unique_ptr` members freely, unlike its `tracked_ptr` members
  ([The rules](../README.md#the-rules), 5).
- The `tracked_ptr` members of the owned object follow the rules of `tracked_ptr`: the object is on the managed
  heap, so they may live in it, and the collector traces them for as long as the owner lives.
- Thread safety is that of `std::unique_ptr`: one thread at a time, or the program's own synchronization.
- Where it belongs: at the edge of the managed world, holding an object from unmanaged memory or for the moment
  between `make_tracked` and the `tracked_ptr` that takes the object. Inside a managed object it buys only a
  deterministic destructor for the sub-object, and it costs what a `tracked_ptr` member does not: the owned object
  is a root the collector finds by its state in every cycle, and the owner's word is one the marking visits. A
  structure of managed objects is held by `tracked_ptr`s; a million `unique_ptr` members is a million roots, and a
  full cycle pays for each.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type of the object: an object type, `const` or not, or `void`. Not an array: `unique_ptr<T[]>` is declared but not defined ([Specializations](#specializations)). |

## Member types

| Type | Definition |
|---|---|
| `element_type` | `T` |
| `pointer` | `T*`, from `std::unique_ptr` |
| `deleter_type` | the library's deleter, which destroys the object on the managed heap, from `std::unique_ptr` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](unique_ptr.md) | constructs the owner |
| `(destructor)` | destroys the object, if any, at once and on the calling thread |
| [operator=](operator_assign.md) | destroys the object, if any, and takes another over |

#### Modifiers

| Function | Description |
|---|---|
| [release](release.md) | hands the raw pointer out and leaves the owner empty |
| [reset](reset.md) | destroys the object, or replaces it |
| [swap](swap.md) | exchanges the objects of two owners |

#### Observers

| Function | Description |
|---|---|
| [get](get.md) | the raw pointer |
| [operator\*, operator->](operator_deref.md) | the object |
| [operator bool](operator_bool.md) | checks whether there is an object |
| [operator unique_ptr\<void\>&](operator_conv.md) | the same owner without its type |
| `get_deleter` | the deleter, from `std::unique_ptr` |

#### Dynamic type

| Function | Description |
|---|---|
| [type](type.md) | the type the object was created with |
| [is](is.md) | checks whether the object was created as a given type |
| [as](as.md) | moves the object into an owner of a given type, when it is one |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator\<=\>](operator_cmp.md) | the comparisons of `std::unique_ptr`, on the addresses |
| [static_pointer_cast, const_pointer_cast, dynamic_pointer_cast](pointer_cast.md) | the casts, moving the ownership into the result |

## Specializations

- `unique_ptr<T[]>` is declared but not defined: managed arrays belong to the containers ([vector](../vector/README.md),
  [array](../array/README.md)).
- `std::hash<unique_ptr<T>>` is the hash of the address, `std::hash<T*>`.

## Complexity

Every operation is constant; a destruction is what the destructor of `T` costs.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Node {
    explicit Node(int id) : id(id) {}
    ~Node() { println("Node {} destroyed", id); }
    int id;
    tracked_ptr<Node> next;
};

// a registry that owns its root: a unique_ptr may live in a global, and
// everything reachable from the Node it owns lives with it
unique_ptr registry = make_tracked<Node>(0);

// the caller decides whether the object stays deterministic (kept as a
// unique_ptr) or goes to the collector (moved into a tracked_ptr)
unique_ptr<Node> make_node(int id) {
    return make_tracked<Node>(id);
}

int main() {
    {
        unique_ptr scoped = make_node(1);
    }  // destroyed here, on this thread

    tracked_ptr shared = make_node(3);  // the collector's Node
    registry->next = shared;            // reachable from the global root
    shared = nullptr;
    println("registry -> {}", registry->next->id);
}
```

Output:

```text
Node 1 destroyed
registry -> 3
Node 0 destroyed
```

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Holder;

struct Part {
    tracked_ptr<Holder> back;
};

struct Holder {
    explicit Holder(const char* kind) : kind(kind) {}
    ~Holder() { println("{} destroyed", kind); }  // run by a sweep
    const char* kind;  // a literal: a destructor the collector runs reads no string
    unique_ptr<Part> owned;   // a root: its object keeps what it reaches
    tracked_ptr<Part> shared;  // a reference the collector may find unreachable
};

// two holders nothing points to, each with a part that points back at it
weak_ptr<Holder> drop_holder(bool own) {
    tracked_ptr h = make_tracked<Holder>(own ? "unique" : "tracked");
    if (own) {
        h->owned = make_tracked<Part>();
        h->owned->back = h;
    } else {
        h->shared = make_tracked<Part>();
        h->shared->back = h;
    }
    return h;
}

int main() {
    weak_ptr<Holder> unique_held = drop_holder(true);
    weak_ptr<Holder> tracked_held = drop_holder(false);
    collector::clear_stack();  // no word of the holders left on the stack
    collector::force_collect(true);  // optional, for the demonstration
    println("alive: {} {}", !unique_held.expired(), !tracked_held.expired());

    if (tracked_ptr h = unique_held.lock()) {
        h->owned.reset();  // the part dies here, and the cycle with it
    }
    collector::clear_stack();
    collector::force_collect(true);  // optional, for the demonstration
    println("alive: {}", !unique_held.expired());
}
```

Output:

```text
tracked destroyed
alive: true false
unique destroyed
alive: false
```

## See also

- [make_tracked](../make_tracked.md): creates a managed object, owned by a `unique_ptr`
- [tracked_ptr](../tracked_ptr/README.md): the pointer the collector follows
- [weak_ptr](../weak_ptr/README.md): a pointer that keeps nothing alive
- [README: Pointers](../README.md#pointers), [README: The rules](../README.md#the-rules),
  [Pointer maps](../../../garbage_collector/overview.md#pointer-maps)
