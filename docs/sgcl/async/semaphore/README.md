[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::semaphore

```cpp
#include <sgcl/async/semaphore.h>   // or <sgcl/async.h>

namespace sgcl::async {
    class semaphore;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::semaphore` holds *n* permits: [acquire](acquire.md) takes one, or an amount together, waiting while
they are not free, and [release](release.md) gives them back. It is Go's `x/sync/semaphore.Weighted` and the counting
semaphore of a buffered channel in one: a limit of tasks at once (`acquire()`, one each) or of bytes or memory in flight
(`acquire(n)`, a file's size, a buffer's), waited for the ways a [channel](../channel/README.md) is: blocking on a
thread, awaited in a task, which holds no thread while it waits, and as a case of a [select](../select.md). It is one
of the family the [mutex](../mutex/README.md) heads.

The free permits are one atomic word: an acquire that finds enough free and nobody waiting takes them with a
compare-exchange and goes on. One that cannot waits on a list in the order the waiters came, under a small lock held
for a few instructions (Go's: a mutex around a list), and a release adds to the word and, when somebody waits, grants
the permits from the head of the list while the head's request fits. A large request at the head is not overtaken
by small ones behind it, so none starves, as in Go. A waiter is one managed object of six words, woken by the
release that grants it its permits: its task handed to the scheduler, its thread woken from the word it parks on, or
its select served.

What differs from `std::counting_semaphore`: the maximum is a value of the constructor, not a template argument, a
release past the maximum is lost rather than undefined, an amount is taken at once, and a task that waits parks no
worker.

## Rules

- A semaphore is an object, not a handle: it is neither copied nor moved. Tasks reach it through the object that holds
  it. Its operations keep its address, an [acquire](acquire.md) while it waits and an [on_acquire](on_acquire.md)
  case until it is destroyed: the semaphore outlives them, as a shared mutex outlives its guards.
- A semaphore never holds more permits than its [max](max.md): what a [release](release.md) would add past it is lost.
- `semaphore(0)`, made closed, has a maximum of one: a release opens it.
- Permits taken by [acquire](acquire.md) are the taker's to give back by [release](release.md); nothing gives them
  back for it. A task abandoned while it holds some (it waits on what was dropped with it, and the collector destroys
  it: [task](../task/README.md#rules)) loses them for good, as a goroutine blocked forever keeps its. A select's case
  ([on_acquire](on_acquire.md)) that is not served gives back what it was granted.
- Waiters are served in the order they came: an acquire, or a [try_acquire](try_acquire.md), does not take permits
  while somebody waits before it. An amount past the maximum can never be taken, and its acquire gives `false` at once.
- In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a semaphore that dies in
  the same sweep, every operation touches nothing of it and wakes no one: an acquire, blocking or not, gives `false`
  at once, a select's case is never served (as one past the max), a release does nothing, and `available()` and
  `max()` give 0 ([the rules of core](../../core/README.md#the-rules), rule 5).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](semaphore.md) | constructs a semaphore with its permits and its maximum |
| `(destructor)` | destroys the semaphore; its waiters are the collector's |

#### Operations

| Function | Description |
|---|---|
| [acquire](acquire.md) | takes a permit or an amount, waiting in a task or on a thread for them |
| [try_acquire](try_acquire.md) | takes a permit or an amount when they are free, without waiting |
| [release](release.md) | gives a permit or an amount back |
| [on_acquire](on_acquire.md) | a case of a select: a call with a permit or an amount taken |

#### Observers

| Function | Description |
|---|---|
| [available](available.md) | the permits free now |
| [max](max.md) | the most permits the semaphore holds |

## Complexity

An acquire that does not wait is a compare-exchange, a release an atomic add and a look at the list's count, both
constant; an acquire that waits makes its waiter and puts it on the list, and a release that finds waiters grants and
wakes them, linear in the number it serves.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Pool {
    async::semaphore slots{3};
    atomic<int> inside = 0;
    atomic<int> most = 0;
};

async::task<> fetch(tracked_ptr<Pool> pool) {
    co_await pool->slots.acquire();  // three at a time
    int now = ++pool->inside;
    int seen = pool->most.load();
    while (now > seen && !pool->most.compare_exchange_weak(seen, now)) {
    }
    co_await async::yield();  // the work
    --pool->inside;
    pool->slots.release();
}

int main() {
    tracked_ptr pool = make_tracked<Pool>();
    vector<async::task<>> tasks;
    for (int i : range(20)) {
        tasks.push_back(async::spawn(fetch(pool)));
    }
    for (auto& t : tasks) {
        t.wait();
    }
    println("never more than 3 at once: {}", pool->most.load() <= 3);
    println("{} free", pool->slots.available());
}
```

Output:

```text
never more than 3 at once: true
3 free
```

## See also

- [mutex](../mutex/README.md): one holder, and the family of the synchronization
- [channel](../channel/README.md): the counting semaphore of a buffered channel; [select](../select.md): its case
- [wait_group](../wait_group/README.md): the wait for a count to reach zero
