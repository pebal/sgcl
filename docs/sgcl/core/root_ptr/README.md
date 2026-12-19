[sgcl](../../README.md) › [core](../README.md)

# sgcl::root_ptr\<T\>

```cpp
#include <sgcl/core/root_ptr.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class T>
    class root_ptr;
}
```

`sgcl::root_ptr<T>` is a root that lives anywhere: a pointer to a managed object held from unmanaged memory (a
global, a `std::vector`, a handle table, a lambda on the heap, the frame of a plain coroutine), the object reachable
for as long as the `root_ptr` exists. Under it is a cell: one word of a managed block of a cache line of them, taken
from the thread's cell allocator in the constructor and given back by the destructor, and this `root_ptr`'s for the
whole time between. A block is a root by state, traced by the collector like any object, and freed by the cycle
that finds every cell of it given back once its allocator has moved on
([how it works: the cells](../../../garbage_collector/how-it-works.md#the-cells-of-the-root_ptrs)). The cell is a
`tracked_ptr` inside a managed object, so a `root_ptr` is a `tracked_ptr` held one step away:
[ptr](ptr.md) is that `tracked_ptr`, by reference, every read is its read and every store its store, with
its barrier, and an [atomic_ref](../atomic_ref.md) over it is the atomic of the root.

`root_ptr` says in its type what it is, with no mode and no test, and has two uses. The first is code that knows it
stands outside the managed heap and wants a root there, the way an interpreter keeps its handles or a program its
globals. The second is inside a managed object: an object that nothing points to and whose work must go on (a
monitor watching other objects, a watcher of a file, a connection that serves itself) keeps itself alive by a
`root_ptr` field set to itself, and lets itself go by clearing it when the work ends, after which the collector
takes it. The cycle through the root is then what the program wants; a `box_ptr` cannot do it, since inside a
managed object it is a traced word and the collector breaks the cycle.

No store ever allocates, so two threads storing into the same `root_ptr` race on one atomic word, as they do on a `tracked_ptr`,
and never on the making of a cell; no move ever takes a cell from another `root_ptr`, so a thread reading through
the cell of a `root_ptr` another thread moves from reads a cell that lives as long as its `root_ptr`. The family,
then: `unique_ptr` owns deterministically, `tracked_ptr` lives on a stack or in a managed object, `to_shared()` is a
shared root, `root_ptr` a root of its own anywhere. Go needs no such type: its collector scans the globals and
the whole heap; here unmanaged memory is the program's, and a root in it says so.

## Rules

- A `root_ptr` is a root wherever it lies, and a root is never part of a cycle the collector breaks: placed inside a
  managed object, a coroutine's frame, or anything else its object reaches back to, it keeps itself and everything
  on the way alive for as long as it holds its object. Roots for objects held from outside belong where the
  collector does not trace: a global, a `static`, a `std` container, `new` memory, the closure a platform keeps; on
  the stack of a plain function one does no harm but a `tracked_ptr` does the same. Inside a managed object, a frame
  or another object of the heap, an object held for the holder's sake is held by a `tracked_ptr`: a `root_ptr` there
  that its object reaches back to by accident keeps both for good, a leak.
- An object that nothing points to keeps itself alive in one of two forms, told apart by who else may refer to it:
  a `root_ptr` field when others may, its own `unique_ptr` in a field when nobody may.
  - Shared, by a `root_ptr` field set to itself. Others reach it by a [weak_ptr](../weak_ptr/README.md) (a timer,
    a registry, a list of listeners), so that the root alone decides how long it lives. The field is set once a
    `tracked_ptr` holds the object, never in its constructor and never through the `unique_ptr` that
    `make_tracked` returned: the object is still its `unique_ptr`'s then, and no pointer may address it
    ([The rules](../README.md#the-rules), 4). Clearing the field hands the object to the collector: a sweep runs
    its destructor once nothing reaches it, under the rules of such destructors
    ([The rules](../README.md#the-rules), 5).
  - Unshared, by its own `unique_ptr`, the one `make_tracked` returned, moved into a `unique_ptr` field of the
    object through the raw pointer taken before the move. Nothing else may address the object, no `tracked_ptr`
    and no `weak_ptr` ([unique_ptr](../unique_ptr/README.md)), so nothing outside holds it: its work runs from
    inside it, or through that raw pointer, which is valid until the clearing. Since nothing outside may address
    the object, only its own methods reset the field, and the destructor runs at that reset, on the thread running
    the method; the collector never runs it. `reset()` nulls the field before
    it destroys the object, so the field survives its own clearing; but a method of the object that clears it goes
    on running while its object is destroyed under it, so it returns at once and touches nothing of the object
    afterwards.

  Either field is cleared on every end of the work (done, an error, a `close()`, a stop request), never in the
  destructor, which does not run while the field holds the object. A clearing forgotten on one of those ends keeps
  the object and everything it reaches for good, a leak; the page of a type that holds itself says when it lets go.
- The object it points at is reachable while the `root_ptr` exists; dropping the last root and every other
  reference lets the next cycle collect it. Destroying a `root_ptr` gives its cell back at once; the block goes with
  the cycle that finds every cell of it free.
- Threads share a `root_ptr` the way they share a `tracked_ptr`: one written by one thread and read by another needs
  the program's own synchronization, or an `atomic_ref` over it ([The rules](../README.md#the-rules), 6). A `root_ptr`
  may be destroyed on any thread, not only the one that made it.
- It addresses an object no `unique_ptr` owns, as a `tracked_ptr` does ([The rules](../README.md#the-rules), 4).
- The constructor registers the thread with the collector, as a `tracked_ptr`'s does.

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
| [(constructor)](root_ptr.md) | takes a cell and stores the pointer in it |
| `(destructor)` | gives the cell back |
| [operator=](operator_assign.md) | stores another pointer in the cell |

#### Modifiers

| Function | Description |
|---|---|
| [reset](reset.md) | stores null or another pointer in the cell |
| [swap](swap.md) | exchanges the pointers of two roots; the cells stay |

#### Observers

| Function | Description |
|---|---|
| [get](get.md) | the raw pointer |
| [operator\*, operator->](operator_deref.md) | the object |
| [operator bool](operator_bool.md) | checks whether the pointer is not null |
| [ptr, operator tracked_ptr\<T\>&](ptr.md) | the `tracked_ptr` the root holds its object by: the cell's word |

#### Dynamic type

| Function | Description |
|---|---|
| [type](type.md) | the type the object was created with |
| [is](is.md) | checks whether the object was created as a given type |
| [as](as.md) | the pointer to the whole object as a given type, or null |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator\<=\>](operator_cmp.md) | compare the addresses, with a `root_ptr`, a `tracked_ptr` or `nullptr` |
| [swap](swap.md) | exchanges the pointers of two roots |
| `operator<<` | writes the address to a `std::ostream`, as `s << p.get()` |

A `weak_ptr` and a `tracked_ptr` of a base class are made from a `root_ptr` directly (`weak_ptr w = root;`,
`tracked_ptr<Base> b = derived_root;`): their constructors and guides from `root_ptr`
([weak_ptr](../weak_ptr/README.md), [tracked_ptr](../tracked_ptr/tracked_ptr.md)).

## Deduction guides

```cpp
template<class T>
root_ptr(tracked_ptr<T>) -> root_ptr<T>;

template<class T>
root_ptr(unique_ptr<T>&&) -> root_ptr<T>;
```

## Specializations

`std::hash<root_ptr<T>>` is the hash of the address, `std::hash<const void*>`.

## Complexity

Every operation is constant. What a `root_ptr` costs: a cell per `root_ptr`, one managed allocation per block of
them (a null takes one too: the `root_ptr` may be assigned to later), one indirection per access, a cell of its own
per copy.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <string>
#include <unordered_map>

using namespace sgcl;

// an interpreter's globals: named roots into the managed heap, kept in a
// std::unordered_map that lives where the interpreter does
struct Value {
    int number;
    tracked_ptr<Value> next;
};

int main() {
    std::unordered_map<std::string, root_ptr<Value>> globals;
    globals["list"] = make_tracked<Value>(1);
    globals["list"]->next = make_tracked<Value>(2);
    globals["alias"] = globals["list"];  // a cell of its own, the same object
    println("{}", globals["alias"]->next->number);

    globals.erase("list");  // the alias still roots the list
    collector::force_collect(true);  // optional, for the demonstration
    println("{}", globals["alias"]->number);
    globals.clear();  // no root left: the list is collectable
}
```

Output:

```text
2
1
```

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int monitors = 0;

struct Subject {
    int id;
};

// watches its subjects without keeping them alive; nothing points to it, so
// while its work lasts it keeps itself alive by a root to itself
struct Monitor {
    Monitor() { ++monitors; }
    ~Monitor() { --monitors; }  // run by a sweep, once the root is cleared

    void check() {
        int alive = 0;
        for (const weak_ptr<Subject>& s : watched) {
            alive += s.expired() ? 0 : 1;
        }
        println("{} of {} subjects alive", alive, watched.size());
        if (alive == 0) {
            self.reset();  // the work is over: from here on the collector's
        }
    }

    vector<weak_ptr<Subject>> watched;
    root_ptr<Monitor> self;
};

// what calls the monitors holds them by weak_ptr, as a timer or a registry does
void start_monitor(vector<weak_ptr<Monitor>>& listeners,
                   const vector<tracked_ptr<Subject>>& subjects) {
    tracked_ptr m = make_tracked<Monitor>();
    for (const tracked_ptr<Subject>& s : subjects) {
        m->watched.push_back(s);
    }
    m->self = m;  // once a tracked_ptr holds it, never in the constructor
    listeners.push_back(m);
}

void tick(const vector<weak_ptr<Monitor>>& listeners) {
    for (const weak_ptr<Monitor>& w : listeners) {
        if (tracked_ptr live = w.lock()) {
            live->check();
        }
    }
}

int main() {
    vector<weak_ptr<Monitor>> listeners;
    vector<tracked_ptr<Subject>> subjects = {make_tracked<Subject>(1), make_tracked<Subject>(2)};
    start_monitor(listeners, subjects);
    collector::clear_stack();  // no word of the monitor left on the stack
    collector::force_collect(true);  // optional, for the demonstration
    println("live monitors: {}", monitors);
    tick(listeners);

    subjects.clear();
    collector::clear_stack();
    collector::force_collect(true);  // optional, for the demonstration
    tick(listeners);  // no subject left: the monitor clears its root
    collector::clear_stack();
    collector::force_collect(true);  // optional, for the demonstration
    println("live monitors: {}", monitors);
}
```

Output:

```text
live monitors: 1
2 of 2 subjects alive
0 of 2 subjects alive
live monitors: 0
```

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// the unshared form: it owns itself by its own unique_ptr, and nothing else
// may point to it, so the program keeps only the raw pointer taken before
struct Countdown {
    explicit Countdown(int n) : left(n) {}
    ~Countdown() { println("destroyed"); }

    bool step() {
        println("{} left", left);
        if (--left > 0) {
            return true;
        }
        self.reset();  // the destructor runs here, on this thread
        return false;  // the object is gone: return, touching nothing of it
    }

    int left;
    unique_ptr<Countdown> self;
};

int main() {
    unique_ptr owner = make_tracked<Countdown>(3);
    Countdown* counter = owner.get();
    counter->self = std::move(owner);  // from here on it holds itself
    collector::force_collect(true);  // optional, for the demonstration
    while (counter->step()) {
    }
    println("after the last step");
}
```

Output:

```text
3 left
2 left
1 left
destroyed
after the last step
```

## See also

- [box_ptr](../box_ptr/README.md): a shared pointer that is a root only in unmanaged memory, traced elsewhere
- [box](../box/README.md): a value of its own that lives anywhere
- [tracked_ptr](../tracked_ptr/README.md): the pointer the root holds its object by
- [unique_ptr](../unique_ptr/README.md), [make_tracked](../make_tracked.md): one deterministic owner
- [atomic_ref](../atomic_ref.md): the atomic of the root
- [Stack roots](../../../garbage_collector/overview.md#stack-roots), [README: The rules](../README.md#the-rules)
- `tests/core/root_ptr.cpp`: every behaviour above, checked
