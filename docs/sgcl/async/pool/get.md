[sgcl](../../README.md) › [async](../README.md) › [pool](README.md)

# sgcl::async::pool\<T\>::get

```cpp
auto get() const;                    // (1)
auto get(duration timeout) const;    // (2)
```

A resource out of the pool: a permit taken, waiting in order while `max_size` resources are out, then the newest
idle resource that is within its times and passes the health check, or a new one made by the pool's function. An
[operation](../operation/README.md) giving `expected<lease, pool_error>`: `co_await p.get()` in a task, which holds no
thread while it waits, `p.get().wait()` on a thread.

1. Waits for as long as it takes, or until the pool is closed.
2. Waits at most `timeout`; a timeout of zero or less looks once.

## How it works

A get that finds an idle resource is carried out at once in the caller, without a task: one hold of the pool's lock
takes a permit and the newest idle resource together. The lock, when it is free, is taken with one compare-exchange; one
that another thread holds is waited for with a short spin, then a park. When none has expired nothing is allocated, and
the resource is moved twice, out of the idle list and into the lease, which is built where the result of `wait()` lies;
`co_await` moves it once more, out of its awaiter. A get that finds expired resources lets go of the lock, makes the
room they are moved into and takes the lock again (rarely more than twice); they are destroyed after the lock. The
health check runs after the lock. A get that waits, or that makes a resource, runs in a task of its own: its frame, a
node on the list of the gets waiting, and the function that makes the resource, called outside the lock.

## Parameters

| Parameter | Description |
|---|---|
| `timeout` | the longest wait for a permit |

## Return value

The operation, nodiscard; carried out, the [lease](../pool-lease/README.md), or a [pool_error](../pool_error/README.md): `closed`, `timed_out`
(2), or `failed` when the function that makes a resource failed, or a move of the `T` it made threw (Exceptions), its permit
given back.

## Complexity

One hold of the lock: a permit, the newest idle resource and the expired ones dropped; a second (rarely more) when
there are expired ones, the room they are moved into made between the holds; the health check; the function that
makes a resource when none is idle.

## Exceptions

- What the health check throws, from the operation carried out: the resource is dropped, its permit given back.
- What the move constructor or the move assignment of `T` throws, from the operation carried out: the resource being
  moved is lost, its permit given back. A throw as the expired resources are dropped from the idle list drops the
  idle resources too. A move from one lease to another that throws (out of the awaiter in `co_await`, or into the
  result of the task a get that waits or makes a resource runs in) leaves the resource in the lease moved from,
  which gives it back to the pool when it ends. On a get that makes a resource, a move of the new `T` that throws is either thrown, as above, or the get's
  `failed`, the exception's `what()` in its message when it is a `std::exception`, the resource lost and its permit
  given back.
- (2) `std::system_error`, from the operation carried out, when the get has to wait and the timer thread cannot be
  started: the get leaves the gets waiting, and a resource handed to it meanwhile goes back to the pool.

The pool stays usable, the gets waiting as they were; the function's exceptions are its `failed`.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::pool<int> numbers([n = 0]() mutable { return ++n; }, {.max_size = 1});
    auto first = numbers.get().wait();
    println("{}", **first);
    auto second = numbers.get(10ms).wait();  // the only one is out
    println("{}", second.error().message());
}
```

Output:

```text
1
timed out
```

## See also

- [lease](../pool-lease/README.md): what a get gives
- [close](close.md): the end of the gets
- [sgcl::async::pool\<T\>](README.md)
