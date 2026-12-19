[sgcl](../../README.md) › [async](../README.md) › [family](README.md)

# sgcl::async::family::lock_guard

```cpp
#include <sgcl/async/family.h>   // or <sgcl/async.h>

namespace sgcl::async::family {
    struct lock_guard;  // owner() const, release()
}
```

The family of the guards: a lock held for a scope and given back at its end, which names the mutex it holds and can
give it up still locked, and declares the family in one line. Its members are
[mutex::guard](../mutex-guard/README.md), [shared_mutex::guard](../shared_mutex-guard/README.md) and
[shared_mutex::shared_guard](../shared_mutex-shared_guard/README.md), what `scoped_lock` and `scoped_lock_shared`
give, `auto g = co_await m.scoped_lock();` in a task and `.wait()` on a thread. It is the part of `std::unique_lock`
a task needs, which cannot hold a `std::unique_lock` across a `co_await` of the lock. How the guard names its mutex
— an `optional<mutex>`, a handle sharing the mutex's state, or a `shared_mutex*`, the address of an object — is the
member's. The family is static: a function over it takes the full class and calls its operations through its own
type.

## Contract

What a function over `req::declares<async::family::lock_guard> auto&` may call: `owner` on a `const` object,
`release` on one it may change.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `owner()` | `owner() const` | the mutex held; nothing (`nullopt`, a null pointer) for a guard moved from or released | required | constant |
| `release()` | `release()` | lets go of the mutex still locked, the caller now unlocks it (`std::unique_lock::release`); the guard holds nothing after it; nothing for an empty guard | required | constant |

The contract asks for no `noexcept`; both are `noexcept` in every member.

The destructor that unlocks, a move and the guard's constructors are each class's own, not the family's.

## Implications

`lock_guard` implies nothing and is implied by nothing; a guard is no [lockable](lockable.md): it holds a lock and
is not one.

## Provider

None. `owner` and `release` read and empty the guard's one word.

## Value

None. Nothing in the library keeps a guard whose type it does not know.

## The form of a function

- A function over any guard takes the full class, `const req::declares<async::family::lock_guard> auto& g` where it
  asks for the owner, `req::declares<async::family::lock_guard> auto& g` where it releases; a task takes a guard
  by value, moved in, since a guard is movable and not copyable. The class's own member runs, a static call, and
  nothing is made at the call.
- A test checks membership with `static_assert(req::declares<T, async::family::lock_guard>)`, and its negation for
  a type outside the family: `std::unique_lock<async::mutex>`, which has `release()` and calls its mutex
  `mutex()`, a class of the program with the two members and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<async::family::lock_guard>;`, and the two members; every
function of the form above takes it then.

## Satisfied by

- [mutex::guard](../mutex-guard/README.md), [shared_mutex::guard](../shared_mutex-guard/README.md),
  [shared_mutex::shared_guard](../shared_mutex-shared_guard/README.md);
- a class with the line and the two members.

Not by `std::lock_guard` or `std::unique_lock`, the mutexes themselves ([mutex](../mutex/README.md),
[shared_mutex](../shared_mutex/README.md)), nor by a class with the same members and no line.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <mutex>

using namespace sgcl;

// Whether any guard still holds its lock
bool holds(const req::declares<async::family::lock_guard> auto& g) {
    return static_cast<bool>(g.owner());
}

int main() {
    async::mutex m;
    async::shared_mutex table;
    auto held = m.scoped_lock().wait();
    auto reading = table.scoped_lock_shared().wait();
    println("{} {}", holds(held), holds(reading));
    auto mine = held.release();
    println("{}", holds(held));
    mine->unlock();
    println("{}", req::declares<std::unique_lock<async::mutex>, async::family::lock_guard>);
}
```

Output:

```text
true true
false
false
```

## See also

- [The families of async](README.md)
- [lockable](lockable.md): the mutexes these guards hold
- [condition_variable::wait](../condition_variable/wait.md): a guard's owner let go of and taken back around a wait
- [req::declares](../../core/req/declares.md)
