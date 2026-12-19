[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::blocking_task\<T\>

```cpp
#include <sgcl/async/blocking.h>   // or <sgcl/async.h>

namespace sgcl::async {
    template<class T>
    class blocking_task {
    public:
        using families = sgcl::families<family::completion>;

        class awaiter;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::blocking_task<T>` is the handle of a job on the [blocking pool](../blocking_pool/README.md), made by
[spawn_blocking](../spawn_blocking.md): `co_await` gives what the job's function returned, or rethrows what it threw,
and so does [wait](wait.md) on a thread; [on_done](on_done.md) is a case of a
[select](../select.md). It is a [task](../task/README.md) for a call that is not a coroutine: the job runs on a thread of the pool
whether or not the handle is kept, and a handle dropped is a job whose result nobody reads.

The handle is one word, a tracked pointer to its job: on a stack, in a task's frame, in a managed object or a
`sgcl::vector` of handles it lies as itself, and a job whose function reaches back to the object holding the handle
is collected with it once it ran. It is move-only, and so is its box: a `std::vector<box<async::blocking_task<T>>>`
holds handles in unmanaged memory, each in a managed object of its own.

## Rules

- The result is in the job: [wait](wait.md) and `co_await` move it out, once;
  [result](result.md) gives a reference to it.
- [wait](wait.md) blocks the calling thread: not from a task on a worker (debug builds assert), where
  the handle is `co_await`ed.
- A default-constructed handle, or one moved from, holds no job: only [done](done.md) may be called
  on it, and it says `false`. A move copies the word and resets the source's.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | What the job's function returns, decayed; `void` for a function that returns nothing. |

## Member types

| Type | Definition |
|---|---|
| `value_type` | `T` |
| `awaiter` | the awaitable of `co_await` on the handle ([wait, operator co_await](wait.md)) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](blocking_task.md) | constructs an empty handle, or takes over another's job |
| `(destructor)` | lets go of the job, which runs on all the same |
| [operator=](operator_assign.md) | takes over another handle's job |

#### Observers

| Function | Description |
|---|---|
| [done](done.md) | checks whether the job ran |

#### Waiting

| Function | Description |
|---|---|
| [wait, operator co_await](wait.md) | waits for the job: its result, or what it threw |
| [on_done](on_done.md) | a case of a select, served once the job ran |

#### Getting the result

| Function | Description |
|---|---|
| [result](result.md) | a reference to the result, waited for first |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <stdexcept>

using namespace sgcl;
using namespace std::chrono_literals;

async::task<> report(async::blocking_task<int> job) {
    try {
        println("got {}", co_await job);
    } catch (const std::exception& e) {
        println("failed: {}", e.what());
    }
}

int main() {
    auto good = async::spawn_blocking([] {
        this_thread::sleep_for(5ms);
        return 42;
    });
    auto bad = async::spawn_blocking([]() -> int {
        throw std::runtime_error("no such host");
    });
    async::spawn(report(std::move(good))).wait();
    async::spawn(report(std::move(bad))).wait();
}
```

Output:

```text
got 42
failed: no such host
```

## See also

- [spawn_blocking](../spawn_blocking.md): what makes the handle
- [blocking_pool](../blocking_pool/README.md): where the job runs
- [task](../task/README.md): the handle of a coroutine
- [promise](../promise/README.md): what carries the result back
- [family::completion](../family/completion.md): the family it declares
