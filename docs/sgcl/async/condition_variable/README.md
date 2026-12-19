[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::condition_variable

```cpp
#include <sgcl/async/condition_variable.h>   // or <sgcl/async.h>

namespace sgcl::async {
    class condition_variable;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::condition_variable` is a wait under the module's [mutex](../mutex/README.md) for a notify, for tasks and
threads alike: Go's `sync.Cond`, and `std::condition_variable_any` over that mutex. A [wait](wait.md)
lets go of the mutex, waits for a notify and takes the mutex back; a task waiting holds no thread, and takes the
mutex back with a `co_await` too.

Under it is a queue of waiters: [notify_one](notify_one.md) takes the first and notifies it,
[notify_all](notify_all.md) every one. A waiter is on the queue before the mutex is let go of, so a notify made under
the mutex after the wait began reaches it, and a notify that comes before the waiter waits is kept in the waiter: no
wakeup is lost between the unlock and the wait. The one that is lost is the one a condition variable loses by
contract: a notify before the wait began finds no waiter, so the waiter checks its condition under the mutex before
it waits, as Go's and the standard's must; the forms of `wait` with a predicate do it.

## Rules

- A condition variable is an object, not a handle: it is neither copied nor moved. Tasks reach it through the object
  that holds it.
- It waits with the module's `mutex`: a task with the [guard](../mutex-guard/README.md) of `scoped_lock`, a thread with that
  guard or with a lock over the mutex, any type with `lock()` and `unlock()`, the standard's BasicLockable:
  `std::unique_lock<sgcl::async::mutex>`, the mutex itself, a lock of the program's own.
- There is no spurious wakeup: a notify wakes the waiter it took from the queue, and a waiter never leaves the queue
  on its own. The condition may still change between the notify and the mutex taken back, so the condition is
  checked under the mutex before every wait, in a loop, as everywhere.
- In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a condition variable that
  dies in the same sweep, every operation touches nothing of it and wakes no one: a notify does nothing, and every
  `wait` returns at once, as a spurious wake, the lock or the guard still held and the predicate not looked at ([the
  rules of core](../../core/README.md#the-rules), rule 5).

## How it works

A wait puts a waiter of two words on the managed heap, its state and, for a task, its frame, and pushes it on the
queue, a concurrent queue without a lock; then it lets go of the mutex and waits. A task is suspended with its frame
in the waiter and holds no thread; a thread parks on the state's word. A notify pops a waiter and swaps its state to
notified with one atomic exchange: a suspended task is handed to the scheduler, on the notifying thread, a parked
thread is woken through the kernel, and a waiter that has not begun to wait yet sees the notify and does not wait.
[notify_all](notify_all.md) hands the tasks it wakes to the scheduler together. Nothing else is allocated: a wait
costs its waiter and the queue's node, a notify nothing.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](condition_variable.md) | constructs a condition variable with no waiter |
| `(destructor)` | destroys the condition variable, which must have no waiter |

#### Notification

| Function | Description |
|---|---|
| [notify_one](notify_one.md) | wakes the first waiter |
| [notify_all](notify_all.md) | wakes every waiter |

#### Waiting

| Function | Description |
|---|---|
| [wait](wait.md) | lets go of the mutex, waits for a notify and takes the mutex back |

## Complexity

A wait makes its waiter and pushes it on the queue, lets go of the mutex and takes it back; a notify pops a waiter
and wakes it: constant.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <mutex>

using namespace sgcl;

struct Queue {
    async::mutex lock;
    async::condition_variable changed;
    vector<int> items;  // guarded by lock
    bool closed = false;  // guarded by lock
};

async::task<int> consumer(tracked_ptr<Queue> q) {
    int sum = 0;
    auto guard = co_await q->lock.scoped_lock();
    for (;;) {
        co_await q->changed.wait(guard, [&] { return !q->items.empty() || q->closed; });
        if (q->items.empty()) {
            co_return sum;  // closed and drained
        }
        sum += q->items.back();
        q->items.pop_back();
    }
}

int main() {
    tracked_ptr q = make_tracked<Queue>();
    async::task<int> c = async::spawn(consumer(q));
    for (int i : range(1, 11)) {
        std::lock_guard guard(q->lock);  // a thread: the standard's guard
        q->items.push_back(i);
        q->changed.notify_one();
    }
    {
        std::lock_guard guard(q->lock);
        q->closed = true;
        q->changed.notify_all();
    }
    println("{}", c.wait());
}
```

Output:

```text
55
```

## See also

- [mutex](../mutex/README.md): what it waits with; [mutex::guard](../mutex-guard/README.md): the task's lock
- [event](../event/README.md): a condition set once, without a mutex
- [shared_mutex](../shared_mutex/README.md): readers and a writer
