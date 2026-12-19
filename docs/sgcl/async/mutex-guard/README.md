[sgcl](../../README.md) › [async](../README.md) › [mutex](../mutex/README.md)

# sgcl::async::mutex::guard

```cpp
#include <sgcl/async/mutex.h>   // or <sgcl/async.h>

namespace sgcl::async {
    class mutex {
    public:
        class guard;   // using families = sgcl::families<family::lock_guard>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::mutex::guard` holds a [mutex](../mutex/README.md) locked for a scope and unlocks it when it is destroyed: what
[scoped_lock](../mutex/scoped_lock.md) gives, `auto guard = co_await m.scoped_lock();` in a task and
`m.scoped_lock().wait()` on a thread. It is `std::lock_guard` for a task, which cannot hold a `std::lock_guard`
across a `co_await` of the lock; on a thread `std::lock_guard<sgcl::async::mutex>` does the same. Like
`std::unique_lock`, it can be moved and can give the mutex up still locked ([release](release.md)), and
it names the mutex it holds ([owner](owner.md)), which a
[condition_variable](../condition_variable/README.md) lets go of and takes back around its wait.

The guard is one word, a tracked word to the mutex's state, as a handle of the mutex is: the state lives as long as
the guard, whatever happens to the mutex's handles meanwhile.

## Rules

- A guard is an object of its scope, not a handle: it holds the lock, which no copy may share.
- Movable, not copyable, not assignable. A move hands the lock over and empties the guard moved from: a guard
  moved from or released holds nothing, its destructor does nothing, and its [owner](owner.md) and
  [release](release.md) give `nullopt`.
- The destructor unlocks the mutex. As every destructor it is noexcept, and it throws nothing: a waiting task whose
  wake ([unlock](../mutex/unlock.md)) would have to start the scheduler's workers and cannot is queued all the same,
  and takes the mutex when the workers next start. Run by the collector (a local of an abandoned task, a member of
  garbage), it unlocks a mutex that lives on, and leaves alone one that dies in the same sweep
  ([the rules of core](../../core/README.md#the-rules), rule 5).

## How it works

A guard allocates nothing: it is made from the word of the mutex's state, a store of a tracked word as the copy of a
handle is, and its end is the [unlock](../mutex/unlock.md). A lock and an unlock through a guard cost that store more
than [lock](../mutex/lock.md) and [unlock](../mutex/unlock.md) alone; a thread that wants neither the guard nor its
store locks with `std::lock_guard<sgcl::async::mutex>`.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](mutex-guard.md) | takes over a locked mutex, or another guard's |
| `(destructor)` | unlocks the mutex, when the guard holds one |

#### Observers

| Function | Description |
|---|---|
| [owner](owner.md) | the mutex the guard holds |

#### Modifiers

| Function | Description |
|---|---|
| [release](release.md) | gives the mutex up, still locked |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Account {
    async::mutex lock;
    int balance = 100;  // guarded by lock
};

async::task<bool> withdraw(tracked_ptr<Account> a, int amount) {
    auto guard = co_await a->lock.scoped_lock();
    if (a->balance < amount) {
        co_return false;  // the guard unlocks on this path too
    }
    a->balance -= amount;
    co_return true;
}

int main() {
    tracked_ptr a = make_tracked<Account>();
    for (int amount : {30, 50, 40}) {
        async::task<bool> t = async::spawn(withdraw(a, amount));
        println("{}: {}", amount, t.wait());
    }
    println("{} left, free: {}", a->balance, a->lock.try_lock());
    a->lock.unlock();
}
```

Output:

```text
30: true
50: true
40: false
20 left, free: true
```

## See also

- [scoped_lock](../mutex/scoped_lock.md): what makes a guard
- [condition_variable::wait](../condition_variable/wait.md): a wait with the guard
- [shared_mutex::guard](../shared_mutex-guard/README.md), [shared_mutex::shared_guard](../shared_mutex-shared_guard/README.md): the
  guards of a shared mutex
- [family::lock_guard](../family/lock_guard.md): the family it declares
- [sgcl::async::mutex](../mutex/README.md)
