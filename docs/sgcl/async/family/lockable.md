[sgcl](../../README.md) › [async](../README.md) › [family](README.md)

# sgcl::async::family::lockable

```cpp
#include <sgcl/async/family.h>   // or <sgcl/async.h>

namespace sgcl::async::family {
    struct lockable;  // lock(), try_lock() -> bool, unlock()
}
```

The family of the mutexes: the standard's Lockable, declared — whatever has a `lock()` that blocks until it holds
the lock, a `try_lock()` that takes it when it is free, and an `unlock()` that gives it back, and declares the
family in one line. Its members are [mutex](../mutex/README.md) and [shared_mutex](../shared_mutex/README.md).
Membership is nominal, as in every family: `std::mutex`, the other mutexes of the standard, a `std::unique_lock` and
a lock of the program's own have the three operations and list nothing, so they are not members until the program
declares them — one line for a class of its own, one specialization of `sgcl::family_traits` for a type of the
standard (the second example). The family is static: a function over it takes the full class and calls its
operations through its own type.

## Contract

What a function over `req::declares<async::family::lockable> auto&` may call, on an object it may change.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `lock()` | `lock()` | blocks the calling thread until it holds the lock | required | constant when the lock is free; a wait otherwise |
| `try_lock()` | `try_lock()`, exactly `bool` | takes the lock when it is free, without waiting: whether it took it | required | constant |
| `unlock()` | `unlock()` | gives the lock back, waking one who waits | required | constant |

The contract asks for no `noexcept`.

`scoped_lock` (the lock held for a scope, the one form a task has), `on_lock` (a case of a select), the shared locks
of a `shared_mutex` and `==` of two handles of a `mutex` are each class's own, not the family's.

## Implications

`lockable` implies nothing and is implied by nothing.

## Provider

None. A mutex's lock is a receive on its channel of one signal, a shared mutex's a turn of its writers and a wait
for its readers to drain.

## Value

None. Nothing in the library keeps a lock whose type it does not know.

## The form of a function

- A function over any lock takes the full class, `req::declares<async::family::lockable> auto& m`, and calls
  `m.lock()`; the class's own member runs, a static call, and nothing is made at the call. The contract is asked of
  the class without its `const`: a `mutex` is a handle whose operations are `const`, so a `const async::mutex` locks
  too; a `shared_mutex` is an object, and a `const` one passes the constraint and fails at its `lock()` in the body.
- [condition_variable::wait](../condition_variable/wait.md) takes no family: any lock with `lock()` and `unlock()`,
  the standard's BasicLockable, as `std::condition_variable_any` does, `std::mutex` and a lock of the program's
  included, with no line.
- A test checks membership with `static_assert(req::declares<T, async::family::lockable>)`, and its negation for a
  type outside the family: `std::mutex`, a class of the program with the three operations and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<async::family::lockable>;`, and the three operations;
every function of the form above takes it then. A type the program cannot change, `std::mutex` or
`std::shared_mutex`, joins through one specialization, written once in the program before its first use (the second
program below):

```cpp
template<>
struct sgcl::family_traits<std::mutex> {
    using families = sgcl::families<async::family::lockable>;
};
```

The library writes none, since nothing in it takes the family.

## Satisfied by

- [mutex](../mutex/README.md) (`const` too), [shared_mutex](../shared_mutex/README.md);
- a class with the line and the three operations; a type of the standard with the program's `family_traits`.

Not by `std::mutex`, a `std::unique_lock` or a lock of the program's without a line, a guard
([mutex::guard](../mutex-guard/README.md), `std::lock_guard`), which holds a lock and is not one, a
[semaphore](../semaphore/README.md), nor a type with `lock()` and `unlock()` alone.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <mutex>

using namespace sgcl;

// Any lock: taken when it is free, without waiting
bool take(req::declares<async::family::lockable> auto& m) {
    return m.try_lock();
}

int main() {
    async::mutex m;
    async::shared_mutex table;
    println("{} {}", take(m), take(m));
    println("{}", take(table));
    m.unlock();
    table.unlock();
    println("{}", req::declares<std::mutex, async::family::lockable>);
}
```

Output:

```text
true false
true
false
```

`std::mutex` declared a lockable by the program, in one specialization:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <mutex>

using namespace sgcl;

template<>
struct sgcl::family_traits<std::mutex> {
    using families = sgcl::families<async::family::lockable>;
};

// Any lock: a count raised under it
void bump(req::declares<async::family::lockable> auto& m, int& count) {
    m.lock();
    ++count;
    m.unlock();
}

int main() {
    std::mutex plain;
    async::mutex handle;
    int count = 0;
    bump(plain, count);
    bump(handle, count);
    println("{} {}", count, req::declares<std::mutex, async::family::lockable>);
}
```

Output:

```text
2 true
```

## See also

- [The families of async](README.md)
- [lock_guard](lock_guard.md): the guards of these locks, which are not locks
- [condition_variable::wait](../condition_variable/wait.md): a wait over any lock with `lock()` and `unlock()`
- [req::declares](../../core/req/declares.md)
