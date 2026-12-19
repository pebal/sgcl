[sgcl](../../README.md) › [core](../README.md)

# sgcl::box\<T\>

```cpp
#include <sgcl/core/box.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class T>
    class box;
}
```

`sgcl::box<T>` is a value that lives anywhere, its tracked pointers included: a `string`, a `slice`, a container, a
handle (`io::file`, `net::connection`, `async::channel`), a `function`, a struct with a `tracked_ptr` member, which
may lie only on a stack or in a managed object ([The rules](../README.md#the-rules), 1), kept in a `box` wherever
else it has to lie: a `std` container, `new` memory, a global or a `static`, an exception object, the closure a
platform keeps. A `box` has the semantics of the value it holds, as `std::optional` has without the empty state: a
copy copies the value, a move moves it, the destructor destroys it at once, and it is never null. A copy of a
`box` holding a handle is a copy of the handle, which shares the handle's object as any copy of it does.

Where the value lies is decided by the address of the `box`, in every constructor. Where the collector reads the
memory (on the stack of a thread, inside a managed object, a buffer of a container or a coroutine's frame) the value
lies in the `box` itself, and the collector sees its tracked pointers with the stack or with the object around it.
Anywhere else the value is made in a managed object of its own that the `box` owns as a
[unique_ptr](../unique_ptr/README.md) does: a root by that ownership, destroyed by the destructor of the `box`. The
program never tests which: access is the same in both. Go has no such type: its collector scans every place a value
can lie. Against [box_ptr](../box_ptr/README.md), which shares an object made elsewhere, a `box` holds a value of
its own.

## Rules

- A `box` lives anywhere. Where it lies in managed memory its value is traced as any member is, so an object
  that reaches back to the `box` holding it is an ordinary cycle, collected; in unmanaged memory the value is a
  root while the `box` exists, so there what it reaches back to stays alive as long as the `box` does. That
  includes unmanaged memory a managed object owns: a `std::vector<box<T>>` member of a managed object `M` holds
  its values as roots, and a value that reaches `M` keeps `M`, and itself, alive for good. Inside a managed object
  hold the values in a container of the library (`sgcl::vector<box<T>>`, or `sgcl::vector<T>`), where they lie in
  place and are traced.
- Managed memory here is an object or an element built as itself (a member, a container's element, a frame's
  local), never the raw bytes of a managed buffer used as storage (a `make_tracked<array<std::byte, N>>()` arena
  with a `box` built in it by placement `new`): the collector reads no words there, as for a `tracked_ptr`
  ([The rules](../README.md#the-rules), 1).
- A `box<T>` holds exactly a `T`: a type derived from `T`, as a value, an argument made in place or a
  `box<Derived>`, is refused at compile time, since the copy would slice it; a derived object is held by a
  [box_ptr](../box_ptr/README.md)`<T>`. The refusal is a constraint of the constructors, so
  `std::is_constructible_v<box<Base>, Derived>` and `std::is_assignable_v<box<Base>&, Derived>` are `false`, and
  the compiler reports no matching constructor (or no viable `=`). A derived object passed through a reference to `T` is caught in Debug builds
  only, where its type is known: by its dynamic type when `T` is polymorphic, or by the type of the managed object it
  starts.
- A copy copies the value, an assignment assigns it, and each `box` keeps its place. A `box` moved from holds what
  the move of `T` left in it, except between two `box`es in unmanaged memory, where the move hands the object over
  and the source holds nothing: it is destroyed or assigned to, and reading it (an access, a copy, a move into a
  stack or a managed object, an assignment from it, a swap of values) is an assertion in debug builds.
- The destructor destroys the value at once, in either place, on the thread that destroys the `box` (the
  collector's thread when the `box` is inside an object the collector frees, such as a `std::vector` member of a
  managed object).
- A `box` holds a pointer to its own room when the value lies in it: it is moved by its move constructor, never by
  a copy of its bytes (`memcpy`, a container that relocates trivially copyable types by bytes).
- Threads share a `box` the way they share the value: one written by one thread and read by another needs the
  program's own synchronization ([The rules](../README.md#the-rules), 6).
- An exception that carries a value with tracked pointers keeps it in a `box` member: the runtime allocates the
  exception, and copies it into a `catch` by value with the copy constructor, a copy of the value.
  `bad_expected_access<E>` shares its error instead, through a [box_ptr](../box_ptr/README.md)
  ([bad_expected_access](../bad_expected_access/README.md)).

## How it works

Every constructor tests the address of the `box`: two ranges, the managed heap and the stack of the calling thread,
and the thread is registered with the collector first, as a `tracked_ptr`'s constructor does. In place, the
constructor of `T` runs in the room of the `box` and nothing is allocated. In unmanaged memory the value is made
in a managed object of its own, one allocation of the size of `T`, which is a root by its owner's state alone, with
no root cell; the destructor runs the destructor of `T` there at once and leaves the slot to the next cycle.

A move between two `box`es in unmanaged memory (a `std::vector` growing) hands the object over: no allocation,
no move of `T`. Every other move runs the move constructor of `T`, and allocates when it lands in unmanaged memory.
An access is one load of the pointer the `box` keeps and no test, in either place.

What it costs: the size of `T` (at least one word) and one word; the test of two ranges per constructor; in
unmanaged memory one managed allocation per value and one indirection per access. A value that must be shared
rather than copied (one object reached from several places) is held by a [box_ptr](../box_ptr/README.md).

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type of the value: one object type, without `const` or `volatile`, that fits in a page (`make_tracked<T>`). An array or a reference is rejected at compile time. |

## Member types

| Type | Definition |
|---|---|
| `value_type` | `T` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](box.md) | makes the value, in place or in a managed object of its own |
| `(destructor)` | destroys the value at once |
| [operator=](operator_assign.md) | assigns the value |

#### Modifiers

| Function | Description |
|---|---|
| [swap](swap.md) | exchanges the values of two `box`es |

#### Observers

| Function | Description |
|---|---|
| [get](get.md) | the address of the value |
| [operator\*, operator->](operator_deref.md) | the value |

## Non-member functions

| Function | Description |
|---|---|
| [swap](swap.md) | exchanges the values of two `box`es |

## Deduction guides

```cpp
template<class T>
box(T) -> box<T>;
```

## Complexity

Every operation is constant, but for the work of `T` (its construction, copy, move, assignment and destruction).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <stdexcept>
#include <string>

using namespace sgcl;

// the place a parse failed, with the line it failed on: a string, which
// is a tracked pointer, so it cannot be a member of the exception itself
struct Context {
    string line;
    size_t column;
};

struct parse_error : runtime_error {
    parse_error(const string& what, Context c)
    : runtime_error(what.c_str())
    , context(std::move(c)) {
    }
    box<Context> context;  // in a managed object of its own while the exception lives
};

int parse(const string& line) {
    for (size_t i : range(line.size())) {
        if (line[i] < '0' || line[i] > '9') {
            throw parse_error("not a digit", Context{line, i});
        }
    }
    return std::stoi(line.c_str());
}

int main() {
    try {
        println("{}", parse("12x4"));
    } catch (const parse_error& e) {
        println("{} at {} in \"{}\"", e.what(), e.context->column, e.context->line);
    }
    println("{}", parse("1234"));
}
```

Output:

```text
not a digit at 2 in "12x4"
1234
```

## See also

- [box_ptr](../box_ptr/README.md): a shared pointer to an object made elsewhere, that lives anywhere
- [root_ptr](../root_ptr/README.md): an explicit root, always alive
- [unique_ptr](../unique_ptr/README.md), [make_tracked](../make_tracked.md): one deterministic owner
- [README: The rules](../README.md#the-rules)
- `tests/core/box.cpp`: every behaviour above, checked; `tests/io/box.cpp` and `NetSocket_Tests.ABoxedConnection`
  in `tests/net/socket.cpp`: the handles of io and net in a box
