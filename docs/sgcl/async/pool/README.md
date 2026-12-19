[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::pool\<T\>

```cpp
#include <sgcl/async/pool.h>   // or <sgcl/async.h>

namespace sgcl::async {
    template<class T>
    class pool {
    public:
        class lease;

        friend bool operator==(const pool& a, const pool& b) noexcept;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::pool<T>` is a pool of resources a function of the program makes: connections to a database, an LDAP,
AMQP or SSH server, sessions of anything that is costly to open and cheap to reuse. Rust's deadpool and bb8, Java's
HikariCP, the pool inside Go's `database/sql`, which every client otherwise writes again. [get](get.md) hands out an
idle resource, or makes a new one while fewer than `max_size` are out, and otherwise waits for one to come back, in
the order the gets came; the [lease](../pool-lease/README.md) it gives returns the resource to the pool when it ends.
A resource older than `max_lifetime` or idle longer than `max_idle_time` is dropped when the pool next looks at it,
one that fails the health check when it would be handed out, one returned past `max_idle` at once.

## Rules

- A pool is a handle: one word, a tracked word to its state, which copies share; [operator==](operator_cmp.md) says
  whether two are the same ([README: Handles](../README.md#handles)). Any thread or task may get from it.
- A lease is a value of the task that holds it: move-only, it gives its resource back at its end, or drops it on
  [discard](../pool-lease/discard.md). A lease that outlives its pool's close drops its resource at its end, and so
  does a lease the collector ends whose resource can hold a tracked word
  ([lease](../pool-lease/README.md#rules)).
- `T` is moved into the pool and out of it: a handle such as `net::connection` is the usual `T`. A move of `T` that
  throws loses the resource being moved and gives its permit back; the lock and the gets waiting stay as they were.
  A move from one lease to another that throws keeps the resource in the lease moved from, which gives it back when
  it ends.
  A move that throws inside the list of idle resources (as the expired ones are moved out of its front and the rest
  moved down, or, for a move-only `T`, as the list grows) drops the idle resources too, all destroyed after the lock;
  the permits stay whole. A growth copies a `T` that can be copied and whose move may throw: a copy that throws loses
  the resource being returned.
- A move of `T`, and the copy a growth makes of such a `T`, run under the pool's lock, which the end of a lease
  takes, in the collector's sweep too: a `T` whose move or copy allocates managed memory must not be pooled. At the
  [memory ceiling](../../core/collector/README.md#the-memory-limit) such an allocation waits for a collection whose
  sweep may wait for the lock. A handle, a `string` or a `tracked_ptr` moves its word and allocates nothing.
- The health check is a quick test of an idle resource, called before it is handed out; a ping is the program's,
  in the task, when it wants one.

## How it works

The leases out and the resources being made are counted against `max_size` as permits, and the permits, the idle
resources and the gets waiting lie under one small lock held for a few instructions, as Go's `database/sql` keeps them
under one mutex. The lock, when it is free, is taken with one compare-exchange in the caller; one that another thread
holds is waited for with a short spin, then a park. A get of an idle resource is one hold of the lock, a permit and the
newest resource together, done at once in the caller without a task and, when none has expired, with no allocation: the
resource is moved out of the idle list and into the lease, which is built in place of the get's result. The idle
resources are a vector, the newest handed out first, a warm connection, and the oldest dropped first. The end of a lease
that finds nobody waiting, the pool open, the resource within its times and room in the idle list is one hold of the
lock and one move of the resource, into the list; anything else is decided in that same hold. The gets that wait are a
list in their order, and the end of a lease hands its resource, with its permit, straight to the first of them, which a
dropped resource's bare permit reaches the same way, for it to make one; a get with a timeout waits on a
[select](../select.md) of its grant and a [timeout](../timeout.md), the grant a flag in the get's node that the
hand-over sets (no channel is made for it), and a get that timed out leaves its node on the list until a hand-over
passes it or the list, grown to twice its length after the last sweep (64 at least, and 64 again once the list empties),
is swept; the close wakes every get waiting. The function that makes a resource is called in a task of the get, outside
the lock; it may be a coroutine function, and its failure, an `expected` holding an error or an exception, is the get's
[pool_error](../pool_error/README.md), its permit given back.

The pool allocates nothing under its lock: the end of a lease takes it, and the collector ends the leases of the
garbage it sweeps. A growth of the idle list (to twice its length, 4 at least, `max_idle` at most) and the room the
expired resources are moved into on their way out are made before the lock: the hold that finds one needed changes
nothing and lets go, the room is made, and the hold is taken again. A lease's end into a full idle list, and a get
that finds expired resources, so take the lock twice (rarely more, when other holds changed the list meanwhile); the
old buffer of the list and the expired resources are destroyed after the lock.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | the resource: a move-constructible object type whose move, and copy, allocate no managed memory ([Rules](#rules)) |

## Member types

| Type | Definition |
|---|---|
| `value_type` | `T` |
| [lease](../pool-lease/README.md) | a resource out of the pool, given back at its end |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](pool.md) | makes a pool of a function that makes the resources, a health check and the options |
| [operator==](operator_cmp.md) | checks whether two pools are the same |

#### Operations

| Function | Description |
|---|---|
| [get](get.md) | an idle resource or a new one, waiting while `max_size` are out |
| [close](close.md) | drops the idle resources and ends the gets |

#### Observers

| Function | Description |
|---|---|
| [size](size.md) | the resources alive, out and idle |
| [idle](idle.md) | the idle resources |
| [closed](closed.md) | checks whether the pool is closed |
| [options](options.md) | the options it was made with |

## Complexity

A get of an idle resource: one hold of the lock, a pop, the health check; a second hold (rarely more) when it finds
expired resources, the room for them made between the holds. A get that waits or makes one: a frame for the get's
task, a node on the list (now and then a sweep of the timed-out ones, amortized constant), and the function's own
cost. A lease's end: one hold of the lock, a move of the resource into the idle list or the hand-over to the first get
waiting; a second hold (rarely more) when the idle list is full and grows, its larger buffer made between the holds.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct connection {
    int id;
    int queries = 0;
};

async::task<int> query(async::pool<connection> conns) {
    auto c = co_await conns.get();
    if (!c) {
        co_return -1;
    }
    ++(*c)->queries;
    co_return (*c)->id;  // the connection goes back when c ends
}

int main() {
    int made = 0;
    async::pool<connection> conns([&made] { return connection{++made}; }, {.max_size = 2});
    for (int i : range(5)) {
        async::spawn(query(conns)).wait();
    }
    println("{} made, {} idle", made, conns.idle());
}
```

Output:

```text
1 made, 1 idle
```

## See also

- [lease](../pool-lease/README.md): the resource out of the pool
- [pool_options](../pool_options.md): the limits
- [pool_error](../pool_error/README.md): why a get gave up
- [semaphore](../semaphore/README.md): permits on their own
