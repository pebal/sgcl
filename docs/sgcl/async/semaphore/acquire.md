[sgcl](../../README.md) › [async](../README.md) › [semaphore](README.md)

# sgcl::async::semaphore::acquire

```cpp
auto acquire() noexcept;            // (1)
auto acquire(size_t n) noexcept;    // (2)
```

Takes permits, waiting while they are not free: one (1), or `n` together (2), after the waiters that came before.
The call does nothing yet; it returns an [operation](../operation/README.md), carried out in one of two ways
([README: Waiting operations](../README.md#waiting-operations)):

- `co_await s.acquire(n)` in a task: the task suspends while the permits are not free, holding no thread, and is
  resumed by the [release](release.md) that grants them.
- `s.acquire(n).wait()` on a thread: blocks the thread until they are granted.

The permits are taken all at once or not at all: a waiter of 8 does not hold 5 of them while it waits for the rest,
and a large request at the head of the waiters is not overtaken by small ones behind it. An `n` of zero is taken at
once; an `n` past [max](max.md) can never be, and the operation gives `false` at once. The permits taken are the
caller's to [release](release.md): a task that holds them and is abandoned (destroyed by the collector) never gives
them back. The operation keeps the semaphore's address: the semaphore outlives it, to the end of its wait.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the permits to take together |

## Return value

An [operation](../operation/README.md). Carried out, by `co_await` or by `.wait()`, it gives a `bool`: `true`, the
permits taken; `false`, only for an `n` past the maximum, with nothing taken.

## Complexity

Constant when the permits are free and nobody waits: a compare-exchange. Otherwise a waiter is made and put on the
list until a release grants it.

## Exceptions

None: the call throws nothing, and the wait wakes nobody.

## Notes

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a semaphore that dies in
the same sweep, `acquire(n).wait()` gives `false` at once, nothing acquired: nothing of its state is read ([the rules
of core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// At most 64 KB of uploads in flight, whatever their number
async::task<> upload(async::semaphore& bytes, size_t size) {
    co_await bytes.acquire(size);
    co_await async::yield();  // the transfer
    bytes.release(size);
}

int main() {
    async::semaphore bytes(65536);
    vector<async::task<>> uploads;
    for (size_t size : {40000, 30000, 20000, 10000}) {
        uploads.push_back(async::spawn(upload(bytes, size)));
    }
    for (auto& u : uploads) {
        u.wait();
    }
    println("{} free", bytes.available());
    println("{}", bytes.acquire(100000).wait());  // past the maximum
}
```

Output:

```text
65536 free
false
```

## See also

- [try_acquire](try_acquire.md): the permits without the wait
- [release](release.md): gives them back
- [on_acquire](on_acquire.md): the acquire as a case of a select
- [sgcl::async::semaphore](README.md)
